#include <SDL.h>
#include "coop.h"
#include "zelda_rtl.h"
#include "variables.h"
#include "audio.h"

// Guest requests tick N, host returns its authoritative input for N. Receiving
// N+1 acknowledges N. A lost reply only needs the previous reply to be resent.
// Bootstrap uses the same ordering for 16 chunks of the host's SRAM.
enum { kChunk = 512, kBootstrap = 8192 / kChunk, kGameMagic = 0x5a334332 };
enum {
  kBootstrapRetryMs = 40, kInitialRetryMs = 24,
  kMinRetryMs = 8, kMaxRetryMs = 80, kExchangeTimeoutMs = 6000,
};
typedef struct GamePacket {
  uint32 magic, game, sequence, features;
  CoopParty party;
  uint16 input;
  uint8 music, reply;
  uint8 data[kChunk];
} GamePacket;

SessionRole coop_role;
bool coop_music_playing;
uint16 coop_guest_input;
static uint32 sequence, game_id;
static GamePacket last_reply;
static int last_size;
static uint32 gameplay_retry_ms;

#ifdef PSP
#define Send Adhoc_SendGame
#define Receive Adhoc_ReceiveGame
#else
// Linux normally uses the launcher's simulated lobby and a second keyboard
// layout. A pair of local processes can also exercise the PSP packet protocol.
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
static int sock = -1;
static struct sockaddr_in peer;
static void Send(const void *buf, int len) {
  sendto(sock, buf, len, 0, (struct sockaddr *)&peer, sizeof(peer));
}
static int Receive(void *buf, int len) {
  struct sockaddr_in src;
  socklen_t n = sizeof(src);
  int r = recvfrom(sock, buf, len, MSG_DONTWAIT, (struct sockaddr *)&src, &n);
  return r > 0 && src.sin_port == peer.sin_port && src.sin_addr.s_addr == peer.sin_addr.s_addr ? r : 0;
}
#endif

static bool Exchange(uint16 *input) {
  bool host = coop_role == kSessionRole_Host;
  bool loading = sequence < kBootstrap;
  int header = offsetof(GamePacket, data);
  int size = loading ? sizeof(GamePacket) : header;
  GamePacket out = { .magic = kGameMagic, .game = game_id, .sequence = sequence,
    .reply = host, .features = g_wanted_zelda_features, .input = *input,
    .party = Coop_Party() };
  if (host && loading)
    memcpy(out.data, g_zenv.sram + sequence * kChunk, kChunk);
  uint32 retry_ms = loading ? kBootstrapRetryMs : gameplay_retry_ms;
  uint32 start = SDL_GetTicks(), sent = start - retry_ms;
  unsigned attempts = 0;
  uint32 last_event_check = start;
  while (true) {
    uint32 now = SDL_GetTicks();
    if (now - start >= kExchangeTimeoutMs)
      return false;
    if (!host && now - sent >= retry_ms) {
      Send(&out, header);
      sent = now;
      if (++attempts > 1 && !loading)
        retry_ms = IntMin(retry_ms * 2, kMaxRetryMs);
    }
    GamePacket in;
    int len = Receive(&in, sizeof(in));
    // Keep quit responsive during long waits, including a queue of stale packets.
    if (now - last_event_check >= 8) {
      SDL_PumpEvents();
      if (SDL_HasEvent(SDL_QUIT))
        return false;
      last_event_check = now;
    }
    if (len <= 0) {
#ifdef PSP
      // A socket error can return immediately instead of waiting for the timeout.
      if (SDL_GetTicks() == now)
#endif
        SDL_Delay(1);
      continue;
    }
    if (len < header || in.magic != kGameMagic || in.game != game_id || in.reply != !host)
      continue;
    if (host && last_size && in.sequence == sequence - 1) {
      Send(&last_reply, last_size);
      continue;
    }
    if (in.sequence != sequence || len != (host ? header : size))
      continue;
    // The next request acknowledges the last completed world tick, including
    // any transition. Never continue from different arrival states.
    if (!loading && memcmp(&in.party, &out.party, sizeof(out.party)) != 0)
      return false;
    if (host) {
      if (!loading) {
        ZeldaApuLock();
        out.music = ZeldaIsMusicPlaying();
        ZeldaApuUnlock();
        coop_guest_input = in.input;
        coop_music_playing = out.music;
      }
      last_reply = out;
      last_size = size;
      Send(&out, size);
    } else if (loading) {
#ifdef PSP
      if (sequence == 0)
        Adhoc_ConfirmGameStarted();
#endif
      memcpy(g_zenv.sram + sequence * kChunk, in.data, kChunk);
      g_wanted_zelda_features = in.features;
    } else {
      // A resent request makes the reply's round-trip time ambiguous.
      if (attempts == 1) {
        uint32 round_trip_ms = SDL_GetTicks() - sent;
        uint32 target_ms = IntMin(IntMax(round_trip_ms * 2 + 4, kMinRetryMs), kMaxRetryMs);
        // React quickly to slower replies and lower the timeout gradually.
        gameplay_retry_ms = IntMax(target_ms, (gameplay_retry_ms * 7 + target_ms) / 8);
      }
      coop_guest_input = *input;
      *input = in.input;
      coop_music_playing = in.music;
    }
    sequence++;
    return true;
  }
}

bool Coop_Start(SessionRole role) {
  coop_role = role;
  if (!role)
    return true;
  Coop_ResetPlayers();
  sequence = last_size = 0;
  gameplay_retry_ms = kInitialRetryMs;
  g_wanted_zelda_features |= kFeatures0_SwitchLR;
#ifdef PSP
  game_id = Adhoc_GameId();
#else
  const char *port = getenv("ZELDA3_COOP_PORT");
  if (!port) {
    return true;
  }
  char *end;
  long base = strtol(port, &end, 10);
  if (*end || base < 1024 || base > 65534)
    return false;
  sock = socket(AF_INET, SOCK_DGRAM, 0);
  peer.sin_family = AF_INET;
  peer.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  peer.sin_port = htons(base + (role == kSessionRole_Guest));
  if (sock < 0 || bind(sock, (struct sockaddr *)&peer, sizeof(peer)) < 0)
    return false;
  peer.sin_port = htons(base + (role == kSessionRole_Host));
  game_id = base;
#endif
  uint16 zero = 0;
  while (sequence < kBootstrap)
    if (!Exchange(&zero))
      return false;
  return true;
}

bool Coop_Frame(uint16 *input) {
#ifndef PSP
  if (sock < 0) {
    const uint8 *keys = SDL_GetKeyboardState(NULL);
    static const SDL_Scancode map[] = {
      SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_U, SDL_SCANCODE_I,
      SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_6,
      SDL_SCANCODE_L, SDL_SCANCODE_O, SDL_SCANCODE_Q, SDL_SCANCODE_E
    };
    coop_guest_input = 0;
    for (int i = 0; i < 12; i++)
      coop_guest_input |= keys[map[i]] << i;
    ZeldaApuLock();
    coop_music_playing = ZeldaIsMusicPlaying();
    ZeldaApuUnlock();
    return true;
  }
#endif
  return Exchange(input);
}

void Coop_Stop(void) {
#ifndef PSP
  if (sock >= 0)
    close(sock);
  sock = -1;
#endif
  Session_GetPlatformProvider()->Leave();
  coop_role = kSessionRole_None;
}
