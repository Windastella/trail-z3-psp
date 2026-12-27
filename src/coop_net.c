#include "snes/ppu.h"
#include "snes/dma.h"
#include "snes/snes_regs.h"
#include <SDL.h>
#include "coop.h"
#include "coop_menu.h"
#include "coop_render.h"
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
  kInputLoadoutSize = 4,
  kGameMagic = 0x5a33433b,
  kJoinGameId = 0,
  kJoinRetryMs = 40,
  kSnapshotRetryMs = 40,
  kSnapshotChunkTimeoutMs = 10000,
  kSnapshotTimeoutMs = 60000,
  kStateTimeoutMs = 6000,    // guest gives up when no state frame arrives
  kEndRetryWindowMs = 1500,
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
  kPacket_End,     // host ended the game, or guest acknowledges it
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
static bool host_start_sent, host_ending;
static uint32 host_end_ms;
static void HostReleaseGuest(void);
#ifndef PSP
static uint32 join_generation;
static uint32 join_base;
#endif

// Host: the position packet being built; guest: the frame being assembled.
static CoopPos host_pos;
static uint8 pos_payload[kCoop_MaxPayload];
static uint32 state_seq;      // host: frames sent
static uint32 state_tick;     // host: last sent, guest: last applied
static uint32 guest_input_seq;
static uint32 guest_state_ack, room_state_seq, palette_state_seq, dialogue_state_seq;
static uint8 dialogue_kind;
static uint32 game_over_obj_seq;
static bool game_over_obj_active;
static bool room_ctx_pending;
static uint32 guest_position;
static int16 last_sent_room = -1;
static uint8 last_sent_module = 0xff;

// Guest: reassembly of a (possibly chunked) frame.
static uint32 asm_seq, asm_total;
static int asm_have;
static uint8 asm_payload[kCoop_MaxPayload];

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
  out.features = guest_position;  // last resolved Player 2 position
  out.total = state_tick;  // last host state applied
  out.input = input;
  out.reply = 0;
  out.music = CoopMenu_GetRequest(out.data);
  SendPacket(&out, (int)offsetof(GamePacket, data) + kInputLoadoutSize);
}

// Host: take the newest input packets the guest queued.
static void HostReceivePackets(void) {
  int header = (int)offsetof(GamePacket, data);
  for (int n = 0; n < kMaxPacketsPerTick; n++) {
    GamePacket in;
    int len = ReceivePacketNonBlocking(&in);
    if (len < header || in.magic != kGameMagic || in.reply != 0 || in.game != game_id)
      break;
    if (host_ending && in.kind == kPacket_End && len == header) {
      HostReleaseGuest();
      return;
    }
    if (in.kind == kPacket_Input &&
        (int32)(in.sequence - guest_input_seq) > 0) {
      guest_input_seq = in.sequence;
      guest_state_ack = in.total;
      coop_guest_input = in.input;
      if (len == header + kInputLoadoutSize)
        CoopMenu_ReceiveRequest(in.music, in.data);
    }
  }
}

static bool GuestApplyPacket(uint32 seq, int len) {
  static CoopPos p;
  if (CoopPos_Decode(asm_payload, len, &p) != len || p.seq != seq)
    return false;
  state_tick = p.seq;
  guest_position = p.guest.world_x | ((uint32)p.guest.world_y << 16);
  ZeldaPlayCoopAudio(&p.audio);
  CoopRender_ApplyPos(&p);
  CoopMenu_ReceiveScene(&p);
  return true;
}

// Guest: assemble + apply host frames. Blocks until at least one complete
// frame has been applied, then drains whatever else is queued so the guest
// never skips a room change.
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
        in.game != game_id)
      continue;
    if (in.kind == kPacket_End && len == header) {
      GamePacket ack = { .magic = kGameMagic, .game = game_id, .kind = kPacket_End };
      SendPacket(&ack, header);
      return false;
    }
    if (in.kind != kPacket_State)
      continue;
    uint32 seq = in.sequence, total = in.total, off = in.features;
    int n = len - header;
    if ((int32)(seq - state_tick) <= 0 || total == 0 ||
        total > sizeof(asm_payload) || off > total ||
        off + (uint32)n > total)
      continue;
    if (seq != asm_seq || off != (uint32)asm_have) {
      if (off != 0)
        continue;  // chunk of a frame that lost its start
      asm_seq = seq;
      asm_total = total;
      asm_have = 0;
    }
    if (total != asm_total)
      continue;
    memcpy(asm_payload + off, in.data, (size_t)n);
    asm_have += n;
    if ((uint32)asm_have != asm_total)
      continue;
    asm_seq = 0;
    asm_have = 0;
    applied |= GuestApplyPacket(seq, (int)total);
  }
  return true;
}

static void HostSendEnd(void) {
  GamePacket out = { .magic = kGameMagic, .game = game_id, .kind = kPacket_End, .reply = 1 };
  SendPacket(&out, (int)offsetof(GamePacket, data));
}

static bool HostFrame(void) {
  PollPspHostSession();
  if (coop_guest_active) {
    HostReceivePackets();
    if (host_ending) {
      if (SDL_GetTicks() - host_end_ms >= kEndRetryWindowMs)
        HostReleaseGuest();
      else
        HostSendEnd();
    }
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

static void HostCaptureDialogue(void) {
  uint8 kind = kCoopDialogue_None;
  if (Coop_IsGameplayDialogue(host_pos.module, host_pos.submodule))
    kind = kCoopDialogue_Show;
  else if (host_pos.module == 18 && host_pos.submodule == 9)
    kind = kCoopDialogue_GameOver;
  const uint16 *map = g_zenv.vram + kCoop_DialogueMapAddr;
  const uint16 *glyphs = g_zenv.vram + kCoop_DialogueGlyphAddr;
  const uint16 *font = g_zenv.vram + kCoop_GameOverFontAddr;
  // Capture after NMI so the border, character reveal and cursor match the
  // displayed frame. Keep the post-close tilemap pending until acknowledged.
  // Leaving Game Over can switch modules before the host redraws BG3.
  // The guest restores its pre-death map when it sees that module change.
  if (dialogue_kind == kCoopDialogue_GameOver && kind == kCoopDialogue_None) {
    dialogue_kind = kCoopDialogue_None;
    dialogue_state_seq = 0;
  }
  if (kind != dialogue_kind ||
      (kind && (memcmp(host_pos.dialogue_map, map, sizeof(host_pos.dialogue_map)) ||
                memcmp(host_pos.dialogue_glyphs, glyphs, sizeof(host_pos.dialogue_glyphs)))) ||
      (kind == kCoopDialogue_GameOver && memcmp(host_pos.game_over_font, font, sizeof(host_pos.game_over_font)))) {
    memcpy(host_pos.dialogue_map, map, sizeof(host_pos.dialogue_map));
    if (kind)
      memcpy(host_pos.dialogue_glyphs, glyphs, sizeof(host_pos.dialogue_glyphs));
    if (kind == kCoopDialogue_GameOver)
      memcpy(host_pos.game_over_font, font, sizeof(host_pos.game_over_font));
    dialogue_state_seq = state_seq;
    dialogue_kind = kind;
  }
  host_pos.dialogue_update = kCoopDialogue_None;
  if ((int32)(guest_state_ack - dialogue_state_seq) < 0)
    host_pos.dialogue_update = kind ? kind : kCoopDialogue_Clear;
}

static void HostCaptureGameOver(void) {
  bool active = host_pos.module == 18;
  const uint16 *obj = g_zenv.vram + kCoop_GameOverObjAddr;
  if (active && (!game_over_obj_active || memcmp(host_pos.game_over_obj, obj, sizeof(host_pos.game_over_obj)))) {
    memcpy(host_pos.game_over_obj, obj, sizeof(host_pos.game_over_obj));
    game_over_obj_seq = state_seq;
  }
  game_over_obj_active = active;
  host_pos.has_game_over_obj = active && (int32)(guest_state_ack - game_over_obj_seq) < 0;

  const DmaChannel *ch = &g_zenv.dma->channel[7];
  host_pos.has_iris = (active || host_pos.module == 16) && (HDMAEN_copy & 0x80) &&
      ch->aBank == 0 && ch->aAdr == 0xf2fb && ch->bAdr == (uint8)WH0;
  if (host_pos.has_iris)
    memcpy(host_pos.iris, hdma_table_dynamic, sizeof(host_pos.iris));
}

void Coop_HostSendState(void) {
  if (coop_role != kSessionRole_Host || !coop_guest_active)
    return;
#ifndef PSP
  if (sock < 0)
    return;  // local second keyboard: no peer to stream to
#endif
  // Save & Quit switches to the title screen, which has its own tilemaps
  // and graphics. End the joined game before publishing any of those frames.
  if (host_ending)
    return;
  if (main_module_index == 23 || main_module_index <= 4) {
    host_ending = true;
    host_end_ms = SDL_GetTicks();
    HostSendEnd();
    return;
  }
  int header = (int)offsetof(GamePacket, data);
  Coop_CapturePos(&host_pos);
  host_pos.seq = ++state_seq;
  state_tick = state_seq;
  // Retry room setup until input acknowledges a frame from this room.
  uint8 room_module = Coop_IsGameplayDialogue(host_pos.module, host_pos.submodule) ?
      saved_module_for_menu : host_pos.module;
  if (host_pos.room != last_sent_room || room_module != last_sent_module) {
    room_state_seq = state_seq;
    room_ctx_pending = true;
    last_sent_room = (int16)host_pos.room;
    last_sent_module = room_module;
  } else if ((int32)(guest_state_ack - room_state_seq) >= 0) {
    room_ctx_pending = false;
  }
  host_pos.has_room_ctx = room_ctx_pending;
  if (room_ctx_pending)
    Coop_FillRoomCtx(&host_pos.room_ctx);
  // Repeat the latest palette until the guest has applied it. Room setup can
  // reload the local palette, so include the authoritative palette with it.
  const uint16 *palette = g_zenv.ppu->cgram;
  if (state_seq == 1 || memcmp(host_pos.palette, palette, sizeof(host_pos.palette))) {
    memcpy(host_pos.palette, palette, sizeof(host_pos.palette));
    palette_state_seq = state_seq;
  }
  host_pos.has_palette = room_ctx_pending || (int32)(guest_state_ack - palette_state_seq) < 0;
  HostCaptureDialogue();
  HostCaptureGameOver();
  int n = CoopPos_Encode(&host_pos, pos_payload, (int)sizeof(pos_payload));
  if (n <= 0)
    return;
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
    memcpy(out.data, pos_payload + off, (size_t)chunk);
    SendPacket(&out, header + chunk);
  }
}

bool Coop_IsRenderOnlyGuest(void) {
  return coop_role == kSessionRole_Guest && coop_guest_active;
}

uint32 Coop_StateTick(void) {
  return state_tick;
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
      if (in.game != game_id || next_chunk != chunks || len != header + kInputLoadoutSize)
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

static void HostReleaseGuest(void) {
  Coop_DisconnectGuest();
  host_ending = host_start_sent = false;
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
    HostReleaseGuest();
    return false;
  }
  game_id = new_game_id;
  CoopMenu_ReceiveRequest(0, NULL);
  guest_input_seq = 0;
  Coop_ResetPlayers();
  GamePacket first;
  if (!HostSendSnapshot(&first)) {
    HostReleaseGuest();
    return false;
  }
  coop_guest_active = true;
  coop_guest_input = first.input;
  guest_input_seq = first.sequence;
  // Force a room context on the first frame so the guest loads the room the
  // snapshot left it in.
  state_seq = state_tick = guest_state_ack = 0;
  dialogue_state_seq = 0;
  dialogue_kind = kCoopDialogue_None;
  game_over_obj_seq = 0;
  game_over_obj_active = false;
  last_sent_room = -1;
  last_sent_module = 0xff;
  return true;
}

static void PollPspHostSession(void) {
#ifdef PSP
  const SessionProvider *session = Session_GetPlatformProvider();
  uint32 ev = session->Poll();
  if (ev & (kSessionEvent_GuestLeft | kSessionEvent_Failed)) {
    HostReleaseGuest();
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
  CoopRender_ResetRoom();
  ZeldaResetCoopGuestAudio();
  guest_position = 0;
  state_seq = 0;
  state_tick = 0;
  guest_input_seq = 0;
  asm_seq = asm_total = 0;
  asm_have = 0;
}

bool Coop_Start(SessionRole role) {
  CoopMenu_Reset();
  coop_role = role;
  coop_guest_active = false;
  host_ending = host_start_sent = false;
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
  *input = CoopMenu_FilterInput(*input);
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
  CoopMenu_Reset();
#ifndef PSP
  if (sock >= 0)
    close(sock);
  sock = -1;
#endif
  Session_GetPlatformProvider()->Leave();
  coop_role = kSessionRole_None;
  coop_guest_active = false;
  host_ending = host_start_sent = false;
  game_id = 0;
  state_seq = 0;
  state_tick = 0;
  guest_input_seq = 0;
  asm_seq = asm_total = 0;
  asm_have = 0;
  last_sent_room = -1;
  last_sent_module = 0xff;
  memset(&host_pos, 0, sizeof(host_pos));
}
