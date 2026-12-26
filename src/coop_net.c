#include <SDL.h>
#include "coop.h"
#include "zelda_rtl.h"
#include "variables.h"
#include "audio.h"
#include "util.h"

// Host-authoritative co-op (COOP_HOST_AUTHORITY.md). The guest sends its
// input upstream every frame and renders the state frames the host sends
// downstream; it never simulates the world. A mid-game join first transfers
// the live SNES snapshot from the host, then the host streams deltas from it.
enum {
  kChunk = 1024,
  kGameMagic = 0x5a334332,
  kJoinGameId = 0,
  kJoinRetryMs = 40,
  kSnapshotRetryMs = 40,
  kSnapshotChunkTimeoutMs = 10000,
  kSnapshotTimeoutMs = 60000,
  kStateTimeoutMs = 6000,    // guest gives up when no state frame arrives
  kInputRetryMs = 16,        // guest resends its input while waiting
  kResyncRetryMs = 100,      // guest resends a resync request
  kMismatchResyncFrames = 120,  // frames a hash mismatch may outlive the drain
  kMaxPacketsPerTick = 64,
};

enum {
  kPacket_Join = 1,
  kPacket_JoinResponse,
  kPacket_SnapshotRequest,
  kPacket_SnapshotData,
  kPacket_Input,   // guest -> host: held buttons + input sequence
  kPacket_State,   // host -> guest: one chunk of a state frame payload
  kPacket_Resync,  // guest -> host: drop the mirrors and rebuild from zero
};

typedef struct GamePacket {
  uint32 magic, game, sequence, features, kind, total;
  uint16 input;
  uint8 music, reply;
  uint8 data[kChunk];
} GamePacket;

SessionRole coop_role;
bool coop_music_playing;
bool coop_guest_active;
uint16 coop_guest_input;

static uint32 game_id;
static bool host_start_sent;
#ifndef PSP
static uint32 join_generation;
static uint32 join_base;
#endif

// Host: mirrors of what the guest holds + frame sequence; guest: the state
// being assembled and the state it currently renders.
static CoopStateStream state_stream;
static CoopWorldState host_state, guest_state;
static uint8 state_payload[kCoopState_MaxPayload];
static uint32 state_seq;      // host: last sent, guest: last applied
static uint32 state_tick;     // host: last sent, guest: last applied
static uint32 guest_input_seq;
static bool host_resync_pending;

// Guest: reassembly of a (possibly chunked) state payload.
static uint32 asm_seq, asm_total;
static int asm_have;
static uint8 asm_payload[kCoopState_MaxPayload];
static bool guest_want_resync;
static uint32 guest_mismatch_frames;
static uint32 guest_resync_ms;
static int state_mismatches;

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

static void PollPspHostSession(void);
static bool ReceiveGuestJoin(GamePacket *out);
static bool HostAcceptGuestJoin(const GamePacket *join);

static void SendGuestInput(uint16 input) {
  GamePacket out;
  memset(&out, 0, sizeof(out));
  out.magic = kGameMagic;
  out.game = game_id;
  out.kind = kPacket_Input;
  out.sequence = ++guest_input_seq;
  out.input = input;
  out.reply = 0;
  SendPacket(&out, (int)offsetof(GamePacket, data));
}

static void SendResyncRequest(void) {
  GamePacket out;
  memset(&out, 0, sizeof(out));
  out.magic = kGameMagic;
  out.game = game_id;
  out.kind = kPacket_Resync;
  out.sequence = state_seq;
  out.reply = 0;
  SendPacket(&out, (int)offsetof(GamePacket, data));
}

// Host: take the newest input and resync packets the guest queued.
static void HostReceivePackets(void) {
  int header = (int)offsetof(GamePacket, data);
  for (int n = 0; n < kMaxPacketsPerTick; n++) {
    GamePacket in;
    int len = ReceivePacketNonBlocking(&in);
    if (len < header || in.magic != kGameMagic || in.reply != 0 || in.game != game_id)
      break;
    if (in.kind == kPacket_Input) {
      if ((int32)(in.sequence - guest_input_seq) > 0) {
        guest_input_seq = in.sequence;
        coop_guest_input = in.input;
      }
    } else if (in.kind == kPacket_Resync) {
      // The guest's state is not the host's: rebuild it from zero.
      CoopStateStream_ResetHost(&state_stream);
    }
  }
}

// Guest: ask the host to rebuild the stream from zero. Retried until the host
// answers with a resync frame.
static void GuestStartResync(void) {
  guest_want_resync = true;
  guest_resync_ms = SDL_GetTicks() - kResyncRetryMs;
}

static void GuestApplyPayload(uint32 seq, int len) {
  CoopStateFrame frame;
  if (!CoopState_ParseHeader(asm_payload, len, &frame) || frame.seq != seq) {
    GuestStartResync();
    return;
  }
  if (state_seq != 0 && (int32)(frame.seq - state_seq) <= 0)
    return;  // already applied
  bool resync_frame = (frame.flags & kCoopStateFlag_Resync) != 0;
  bool gap = state_seq != 0 && frame.seq != state_seq + 1;
  if (resync_frame) {
    // The host dropped its mirrors, so its deltas are relative to zero.
    memset(&guest_state, 0, sizeof(guest_state));
    memset(g_zenv.ppu->vram, 0, sizeof(g_zenv.ppu->vram));
    memset(g_zenv.sram, 0, kCoopState_SramBytes);
    guest_want_resync = false;
    guest_mismatch_frames = 0;
  }
  bool matched = false;
  if (CoopStateStream_Apply(asm_payload, len, &frame, &guest_state,
                            g_zenv.ppu->vram, g_zenv.sram, &matched) < 0) {
    GuestStartResync();
    return;
  }
  state_seq = frame.seq;
  state_tick = guest_state.tick;
  Coop_ApplyWorldState(&guest_state);
  if (matched) {
    guest_mismatch_frames = 0;
  } else {
    // VRAM/SRAM deltas are budgeted, so a large change (room transition) takes
    // several frames to arrive; only a mismatch that outlives the drain is a
    // real divergence.
    state_mismatches++;
    if (++guest_mismatch_frames >= kMismatchResyncFrames) {
      guest_mismatch_frames = 0;
      GuestStartResync();
    }
  }
  // A resync frame describes the state from zero, so a gap before it does not
  // matter; any other gap means a delta was lost.
  if (gap && !resync_frame)
    GuestStartResync();
}

// Guest: assemble + apply host state frames. Blocks until at least one
// complete frame has been applied, then drains whatever else is queued so a
// slow guest applies every delta in order instead of skipping frames.
static bool GuestFrame(uint16 input) {
  int header = (int)offsetof(GamePacket, data);
  uint32 start = SDL_GetTicks();
  uint32 last_send = start - kInputRetryMs, last_check = start;
  bool applied = false;
  SendGuestInput(input);
  while (true) {
    uint32 now = SDL_GetTicks();
    if (now - start >= kStateTimeoutMs)
      return false;
    if (now - last_send >= kInputRetryMs) {
      SendGuestInput(input);
      last_send = now;
    }
    if (guest_want_resync && now - guest_resync_ms >= kResyncRetryMs) {
      SendResyncRequest();
      guest_resync_ms = now;
    }
    GamePacket in;
    int len = applied ? ReceivePacketNonBlocking(&in) : ReceivePacket(&in);
    if (len <= 0) {
      if (applied)
        break;
      if (PumpEvents(&last_check))
        return false;
      SDL_Delay(1);
      continue;
    }
    if (PumpEvents(&last_check))
      return false;
    if (len < header || in.magic != kGameMagic || in.reply != 1 ||
        in.game != game_id || in.kind != kPacket_State)
      continue;
    uint32 seq = in.sequence, total = in.total, off = in.features;
    int n = len - header;
    if (total == 0 || total > sizeof(asm_payload) || off > total ||
        off + (uint32)n > total)
      continue;
    if (seq != asm_seq || off != (uint32)asm_have) {
      if (off != 0)
        continue;  // chunk of a frame that lost its start
      asm_seq = seq;
      asm_total = total;
      asm_have = 0;
    }
    memcpy(asm_payload + off, in.data, (size_t)n);
    asm_have += n;
    if ((uint32)asm_have != asm_total)
      continue;
    asm_seq = 0;
    asm_have = 0;
    GuestApplyPayload(seq, (int)total);
    applied = true;
  }
  return true;
}

static bool HostFrame(void) {
  PollPspHostSession();
  if (coop_guest_active) {
    HostReceivePackets();
    coop_music_playing = ZeldaReadMusicPlayingSnapshot();
    return true;
  }
#ifdef PSP
  if (!host_start_sent)
    return true;
#endif
  if (Coop_CanJoin()) {
    GamePacket join;
    if (ReceiveGuestJoin(&join))
      HostAcceptGuestJoin(&join);
  }
  return true;
}

void Coop_HostSendState(void) {
  if (coop_role != kSessionRole_Host || !coop_guest_active)
    return;
#ifndef PSP
  if (sock < 0)
    return;  // local second keyboard: no peer to stream to
#endif
  int header = (int)offsetof(GamePacket, data);
  Coop_CaptureWorldState(&host_state);
  host_state.tick = ++state_tick;
  int n = CoopStateStream_Build(&state_stream, &host_state, g_zenv.vram, g_zenv.sram,
                                state_payload, (int)sizeof(state_payload));
  if (n < 0)
    return;
  state_seq = state_stream.seq;
  for (int off = 0; off < n; off += kChunk) {
    int chunk = IntMin(kChunk, n - off);
    GamePacket out;
    memset(&out, 0, sizeof(out));
    out.magic = kGameMagic;
    out.game = game_id;
    out.kind = kPacket_State;
    out.sequence = state_seq;
    out.total = (uint32)n;
    out.features = (uint32)off;
    out.reply = 1;
    memcpy(out.data, state_payload + off, (size_t)chunk);
    SendPacket(&out, header + chunk);
  }
}

bool Coop_IsRenderOnlyGuest(void) {
  return coop_role == kSessionRole_Guest && coop_guest_active;
}

uint32 Coop_StateTick(void) {
  return state_tick;
}

int Coop_StateMismatches(void) {
  return state_mismatches;
}

bool Coop_StateSynced(void) {
  return !guest_want_resync && guest_mismatch_frames == 0;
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
    if (in.kind == kPacket_Input) {
      if (in.game != game_id || next_chunk != chunks || len != header)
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

static bool HostAcceptGuestJoin(const GamePacket *join) {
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
  guest_input_seq = 0;
  Coop_ResetPlayers();
  GamePacket first;
  if (!HostSendSnapshot(&first)) {
    FailHostJoin();
    return false;
  }
  coop_guest_active = true;
  coop_guest_input = first.input;
  guest_input_seq = first.sequence;
  // The guest just loaded the snapshot the host sent, so that state is the
  // baseline for every delta that follows.
  state_tick = 0;
  Coop_CaptureWorldState(&host_state);
  host_state.tick = 0;
  CoopStateStream_SyncHost(&state_stream, &host_state, g_zenv.vram, g_zenv.sram);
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

// Guest: the loaded snapshot left ppu/dma/g_ram equal to the host's state at
// join time, which is the baseline the host's deltas are relative to.
static void GuestInitState(void) {
  memset(&guest_state, 0, sizeof(guest_state));
  Coop_CaptureWorldState(&guest_state);
  guest_state.tick = 0;
  guest_state.seq = 0;
  state_seq = 0;
  state_tick = 0;
  guest_input_seq = 0;
  asm_seq = asm_total = 0;
  asm_have = 0;
  guest_want_resync = false;
  guest_mismatch_frames = 0;
  state_mismatches = 0;
}

bool Coop_Start(SessionRole role) {
  coop_role = role;
  coop_guest_active = false;
  host_start_sent = false;
  if (!role)
    return true;
  Coop_ResetPlayers();
  game_id = 0;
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
  GuestInitState();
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
    GuestInitState();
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
  if (coop_role == kSessionRole_Host)
    return HostFrame();
  if (!coop_guest_active)
    return false;
  if (!GuestFrame(*input)) {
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
  state_seq = 0;
  state_tick = 0;
  guest_input_seq = 0;
  asm_seq = asm_total = 0;
  asm_have = 0;
  guest_want_resync = false;
  guest_mismatch_frames = 0;
  memset(&state_stream, 0, sizeof(state_stream));
  memset(&guest_state, 0, sizeof(guest_state));
}
