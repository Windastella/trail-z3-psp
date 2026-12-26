#include <SDL.h>
#include "coop.h"
#include "zelda_rtl.h"
#include "variables.h"
#include "audio.h"
#include "util.h"

// Guest requests tick N; host returns its authoritative input for N. Receiving
// N+1 acknowledges N. A lost reply only needs the previous reply to be resent.
// A mid-game join first transfers the live SNES snapshot from the host.
enum {
  kChunk = 1024,
  kGameMagic = 0x5a334332,
  kJoinGameId = 0,
  kJoinRetryMs = 40,
  kSnapshotRetryMs = 40,
  kSnapshotChunkTimeoutMs = 10000,
  kSnapshotTimeoutMs = 60000,
  kInitialRetryMs = 24,
  kMinRetryMs = 8,
  kMaxRetryMs = 80,
  kExchangeTimeoutMs = 6000,
};

enum {
  kPacket_Join = 1,
  kPacket_JoinResponse,
  kPacket_SnapshotRequest,
  kPacket_SnapshotData,
  kPacket_Gameplay,
};

typedef struct GamePacket {
  uint32 magic, game, sequence, features, kind, total;
  CoopParty party;
  uint16 input;
  uint8 music, reply;
  uint8 data[kChunk];
} GamePacket;

SessionRole coop_role;
bool coop_music_playing;
bool coop_guest_active;
uint16 coop_guest_input;

static uint32 sequence, game_id;
static GamePacket last_reply;
static int last_size;
static uint32 gameplay_retry_ms;
static bool host_start_sent;
#ifndef PSP
static uint32 join_generation;
static uint32 join_base;
#endif

#ifdef PSP
static void SendPacket(const GamePacket *p, int size) { Adhoc_SendGame(p, size); }
static int ReceivePacket(GamePacket *p) { return Adhoc_ReceiveGame(p, (int)sizeof(*p)); }
static int ReceivePacketNonBlocking(GamePacket *p) {
  return Adhoc_ReceiveGameTimeout(p, (int)sizeof(*p), 0);
}
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
static int sock = -1;
static struct sockaddr_in peer;
static void SendPacket(const GamePacket *p, int size) {
  if (sock >= 0)
    sendto(sock, p, (size_t)size, 0, (struct sockaddr *)&peer, sizeof(peer));
}
static int ReceivePacket(GamePacket *p) {
  if (sock < 0)
    return 0;
  struct sockaddr_in src;
  socklen_t n = sizeof(src);
  int r = recvfrom(sock, p, sizeof(*p), MSG_DONTWAIT, (struct sockaddr *)&src, &n);
  return r > 0 && src.sin_port == peer.sin_port && src.sin_addr.s_addr == peer.sin_addr.s_addr ? r : 0;
}
static int ReceivePacketNonBlocking(GamePacket *p) { return ReceivePacket(p); }
#endif

static bool PumpEvents(uint32 *last_check) {
  uint32 now = SDL_GetTicks();
  if (now - *last_check >= 8) {
    SDL_PumpEvents();
    *last_check = now;
    if (SDL_HasEvent(SDL_QUIT))
      return true;
  }
  return false;
}

static bool ExchangeGameplay(uint16 *input, GamePacket *first_request) {
  bool host = coop_role == kSessionRole_Host;
  int header = (int)offsetof(GamePacket, data);
  GamePacket out;
  memset(&out, 0, sizeof(out));
  out.magic = kGameMagic;
  out.game = game_id;
  out.sequence = sequence;
  out.kind = kPacket_Gameplay;
  out.features = g_wanted_zelda_features;
  out.party = Coop_Party();
  out.input = *input;
  out.reply = host ? 1 : 0;
  uint32 retry_ms = gameplay_retry_ms;
  uint32 start = SDL_GetTicks(), sent = start - retry_ms;
  unsigned attempts = 0;
  uint32 last_event_check = start;
  bool use_first = host && first_request != NULL;

  while (true) {
    uint32 now = SDL_GetTicks();
    if (now - start >= kExchangeTimeoutMs)
      return false;
    if (!host && now - sent >= retry_ms) {
      SendPacket(&out, header);
      sent = now;
      if (++attempts > 1)
        retry_ms = IntMin(retry_ms * 2, kMaxRetryMs);
    }
    GamePacket in;
    int len;
    if (use_first) {
      in = *first_request;
      len = header;
      use_first = false;
    } else {
      len = ReceivePacket(&in);
    }
    if (len <= 0) {
      if (PumpEvents(&last_event_check))
        return false;
      SDL_Delay(1);
      continue;
    }
    // Keep quit responsive during long waits, including a queue of stale packets.
    if (PumpEvents(&last_event_check))
      return false;
    if (len < header || in.magic != kGameMagic || in.kind != kPacket_Gameplay ||
        in.reply != (uint8)!host || in.game != game_id)
      continue;
    if (host && last_size && in.sequence == sequence - 1) {
      SendPacket(&last_reply, last_size);
      continue;
    }
    if (in.sequence != sequence)
      continue;
    // The next request acknowledges the last completed world tick, including
    // any transition. Never continue from different arrival states.
    if (memcmp(&in.party, &out.party, sizeof(out.party)) != 0)
      return false;
    if (host) {
      out.music = ZeldaReadMusicPlayingSnapshot();
      coop_guest_input = in.input;
      coop_music_playing = out.music;
      last_reply = out;
      last_size = header;
      SendPacket(&out, header);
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

static bool GuestJoinAndReceiveSnapshot(void) {
  int header = (int)offsetof(GamePacket, data);
  GamePacket join;
  memset(&join, 0, sizeof(join));
  join.magic = kGameMagic;
  join.kind = kPacket_Join;
  join.game = game_id;
  join.features = g_wanted_zelda_features;
  join.reply = 0;
  uint32 start = SDL_GetTicks();
  uint32 sent = start - kJoinRetryMs;
  uint32 last_event_check = start;
  uint32 game = 0, total = 0;
  while (true) {
    uint32 now = SDL_GetTicks();
    if (now - start >= kSnapshotTimeoutMs)
      return false;
    if (now - sent >= kJoinRetryMs) {
      SendPacket(&join, header);
      sent = now;
    }
    GamePacket in;
    int len = ReceivePacket(&in);
    if (len <= 0) {
      if (PumpEvents(&last_event_check))
        return false;
      SDL_Delay(1);
      continue;
    }
    if (PumpEvents(&last_event_check))
      return false;
    if (len < header || in.magic != kGameMagic || in.reply != 1 ||
        in.kind != kPacket_JoinResponse || in.game == kJoinGameId)
      continue;
    game = in.game;
    total = in.total;
    g_wanted_zelda_features = in.features;
#ifdef PSP
    Adhoc_ConfirmGameStarted();
#endif
    break;
  }
  if (total == 0 || total > 0x4000000u)
    return false;
  ByteArray snapshot = { 0 };
  ByteArray_Resize(&snapshot, total);
  size_t chunks = (total + kChunk - 1) / kChunk;
  uint32 transfer_start = SDL_GetTicks();
  for (size_t chunk = 0; chunk < chunks; ) {
    GamePacket req;
    memset(&req, 0, sizeof(req));
    req.magic = kGameMagic;
    req.game = game;
    req.kind = kPacket_SnapshotRequest;
    req.sequence = (uint32)chunk;
    req.reply = 0;
    uint32 req_start = SDL_GetTicks();
    uint32 req_sent = req_start - kSnapshotRetryMs;
    bool got = false;
    while (!got) {
      uint32 now = SDL_GetTicks();
      if (now - req_start >= kSnapshotChunkTimeoutMs ||
          now - transfer_start >= kSnapshotTimeoutMs) {
        ByteArray_Destroy(&snapshot);
        return false;
      }
      if (now - req_sent >= kSnapshotRetryMs) {
        SendPacket(&req, header);
        req_sent = now;
      }
      GamePacket in;
      int len = ReceivePacket(&in);
      if (len <= 0) {
        if (PumpEvents(&last_event_check)) {
          ByteArray_Destroy(&snapshot);
          return false;
        }
        SDL_Delay(1);
        continue;
      }
      if (PumpEvents(&last_event_check)) {
        ByteArray_Destroy(&snapshot);
        return false;
      }
      if (len < (int)sizeof(GamePacket) || in.magic != kGameMagic || in.reply != 1 ||
          in.kind != kPacket_SnapshotData || in.game != game ||
          in.sequence != (uint32)chunk)
        continue;
      size_t off = chunk * kChunk;
      size_t n = total - off;
      if (n > kChunk)
        n = kChunk;
      memcpy(snapshot.data + off, in.data, n);
      got = true;
    }
    chunk++;
  }
  game_id = game;
  bool loaded = ZeldaLoadSnapshot(snapshot.data, snapshot.size);
  ByteArray_Destroy(&snapshot);
  return loaded;
}

static bool HostSendSnapshot(GamePacket *first_request) {
  ByteArray snapshot = { 0 };
  ZeldaSaveSnapshot(&snapshot);
  size_t total = snapshot.size;
  size_t chunks = (total + kChunk - 1) / kChunk;
  int header = (int)offsetof(GamePacket, data);
  GamePacket join_response;
  memset(&join_response, 0, sizeof(join_response));
  join_response.magic = kGameMagic;
  join_response.game = game_id;
  join_response.kind = kPacket_JoinResponse;
  join_response.features = g_wanted_zelda_features;
  join_response.total = (uint32)total;
  join_response.reply = 1;
  SendPacket(&join_response, header);
  uint32 start = SDL_GetTicks();
  uint32 last_event_check = start;
  uint32 last_progress = start;
  size_t next_chunk = 0;
  while (true) {
    uint32 now = SDL_GetTicks();
    if (now - start >= kSnapshotTimeoutMs || now - last_progress >= kSnapshotChunkTimeoutMs) {
      ByteArray_Destroy(&snapshot);
      return false;
    }
    GamePacket in;
    int len = ReceivePacket(&in);
    if (len <= 0) {
      if (PumpEvents(&last_event_check)) {
        ByteArray_Destroy(&snapshot);
        return false;
      }
      SDL_Delay(1);
      continue;
    }
    if (PumpEvents(&last_event_check)) {
      ByteArray_Destroy(&snapshot);
      return false;
    }
    if (len < header || in.magic != kGameMagic || in.reply != 0)
      continue;
    if (in.kind == kPacket_Join) {
      SendPacket(&join_response, header);
      continue;
    }
    if (in.kind == kPacket_SnapshotRequest) {
      if (in.game != game_id)
        continue;
      size_t chunk = in.sequence;
      if (chunk >= chunks || chunk > next_chunk)
        continue;
      if (chunk == next_chunk) {
        next_chunk++;
        last_progress = SDL_GetTicks();
      }
      size_t off = chunk * kChunk;
      size_t n = total - off;
      if (n > kChunk)
        n = kChunk;
      GamePacket data;
      memset(&data, 0, sizeof(data));
      data.magic = kGameMagic;
      data.game = game_id;
      data.kind = kPacket_SnapshotData;
      data.sequence = (uint32)chunk;
      data.total = (uint32)total;
      data.reply = 1;
      memcpy(data.data, snapshot.data + off, n);
      SendPacket(&data, (int)sizeof(data));
      continue;
    }
    if (in.kind == kPacket_Gameplay) {
      if (in.game != game_id || next_chunk != chunks || len != header || in.sequence != 0)
        continue;
      *first_request = in;
      ByteArray_Destroy(&snapshot);
      return true;
    }
  }
}


static bool ReceiveGuestJoin(GamePacket *out) {
  int header = (int)offsetof(GamePacket, data);
  GamePacket in;
  int len = ReceivePacketNonBlocking(&in);
  if (len < header || in.magic != kGameMagic || in.reply != 0 ||
      in.kind != kPacket_Join || in.game != game_id)
    return false;
  *out = in;
  return true;
}

static void FailHostJoin(void) {
  Coop_DisconnectGuest();
  host_start_sent = false;
  game_id = 0;
#ifdef PSP
  Session_GetPlatformProvider()->HostReopenSlot();
#endif
}

static bool HostAcceptGuestJoin(uint16 *input, const GamePacket *join) {
  (void)join;
#ifdef PSP
  uint32 new_game_id = Adhoc_GameId();
  // The join packet includes the ID from Start and also acknowledges it.
  Adhoc_ConfirmGameStarted();
#else
  uint32 new_game_id = 0x10000000u + (join_base & 0xffffu) + (++join_generation);
#endif
  if (new_game_id == 0 || new_game_id == kJoinGameId) {
    FailHostJoin();
    return false;
  }
  game_id = new_game_id;
  sequence = 0;
  last_size = 0;
  gameplay_retry_ms = kInitialRetryMs;
  Coop_ResetPlayers();
  GamePacket first;
  if (!HostSendSnapshot(&first)) {
    FailHostJoin();
    return false;
  }
  coop_guest_active = true;
  if (!ExchangeGameplay(input, &first)) {
    FailHostJoin();
    return false;
  }
  return true;
}

static void PollPspHostSession(void) {
#ifdef PSP
  const SessionProvider *session = Session_GetPlatformProvider();
  uint32 ev = session->Poll();
  if (ev & (kSessionEvent_GuestLeft | kSessionEvent_Failed)) {
    if (coop_guest_active)
      Coop_DisconnectGuest();
    host_start_sent = false;
    game_id = 0;
    session->HostReopenSlot();
    return;
  }
  if (!coop_guest_active && !host_start_sent && session->GuestReady() && Coop_CanJoin()) {
    session->HostSendStart();
    host_start_sent = true;
    game_id = Adhoc_GameId();
  }
#endif
}

bool Coop_Start(SessionRole role) {
  coop_role = role;
  coop_guest_active = false;
  host_start_sent = false;
  if (!role)
    return true;
  Coop_ResetPlayers();
  sequence = 0;
  last_size = 0;
  game_id = 0;
  gameplay_retry_ms = kInitialRetryMs;
  g_wanted_zelda_features |= kFeatures0_SwitchLR;
#ifdef PSP
  if (role == kSessionRole_Host) {
    // The launcher already Started the Ad Hoc session. Play solo while
    // advertising until a guest joins.
    return true;
  }
  game_id = Adhoc_GameId();
  if (!GuestJoinAndReceiveSnapshot()) {
    coop_role = kSessionRole_None;
    return false;
  }
  coop_guest_active = true;
  return true;
#else
  const char *port = getenv("ZELDA3_COOP_PORT");
  if (!port) {
    if (role == kSessionRole_Host || role == kSessionRole_Guest)
      coop_guest_active = true;  // local second keyboard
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
  if (sock < 0 || bind(sock, (struct sockaddr *)&peer, sizeof(peer)) < 0) {
    if (sock >= 0) {
      close(sock);
      sock = -1;
    }
    return false;
  }
  peer.sin_port = htons(base + (role == kSessionRole_Host));
  if (role == kSessionRole_Guest) {
    if (!GuestJoinAndReceiveSnapshot()) {
      Coop_Stop();
      return false;
    }
    coop_guest_active = true;
  } else {
    join_base = (uint32)base;
    join_generation = 0;
  }
  return true;
#endif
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
    coop_music_playing = ZeldaReadMusicPlayingSnapshot();
    return true;
  }
#endif
  if (coop_role == kSessionRole_Host) {
    PollPspHostSession();
    if (coop_guest_active) {
      if (!ExchangeGameplay(input, NULL)) {
        FailHostJoin();
      }
      return true;
    }
#ifdef PSP
    if (!host_start_sent)
      return true;
#endif
    if (Coop_CanJoin()) {
      GamePacket join;
      if (ReceiveGuestJoin(&join))
        HostAcceptGuestJoin(input, &join);
    }
    return true;
  }
  if (!coop_guest_active)
    return false;
  if (!ExchangeGameplay(input, NULL)) {
    coop_guest_active = false;
    return false;
  }
  return true;
}

void Coop_Stop(void) {
#ifndef PSP
  if (sock >= 0)
    close(sock);
  sock = -1;
#endif
  Session_GetPlatformProvider()->Leave();
  coop_role = kSessionRole_None;
  coop_guest_active = false;
  host_start_sent = false;
  game_id = 0;
}
