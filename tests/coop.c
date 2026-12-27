// Thin-guest co-op harness (COOP_HOST_AUTHORITY.md). Runs two real Linux game
// loops: the host simulates and streams only positions/config, the guest
// rebuilds the map locally and draws the two player sprites. Both dump a
// digest of their background VRAM, which tests/coop.sh compares.
#include <SDL.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include "src/launcher.h"
#include "src/coop.h"
#include "src/coop_menu.h"
#include "src/coop_render.h"
#include "src/overworld.h"
#include "src/zelda_rtl.h"
#include "src/variables.h"
#include "src/hud.h"
#include "src/misc.h"
#include "src/messaging.h"
#include "src/sprite.h"
#include "src/ancilla.h"
#include "snes/ppu.h"
#include "snes/dma.h"

static bool guest, test_carry, carry_bomb, carry_contested;
static bool test_save_quit, saw_save_menu, dropped_end;
static int carry_slot = -1;
static unsigned sends;
static unsigned bow_shots[2];
static bool arrows_overlap;
static bool wide_check_pending;
static bool wide_check_done;

typedef struct ProjectileTest {
  const char *name;
  uint8 item, type;
  uint16 input;
} ProjectileTest;

static const ProjectileTest kProjectileTests[] = {
  { "boomerang", 2, 5, 2 },
  { "fire-rod", 6, 2, 2 },
  { "ice-rod", 7, 11, 2 },
  { "hookshot", 3, 31, 2 },
  { "bomb", 4, 7, 2 },
  { "sword-beam", 0, 12, 1 },
};

enum { kHostFire = 8, kGuestFire = 170, kProjectileEnd = 260 };
static const ProjectileTest *projectile;
static unsigned launches[2], projectile_slots;

static bool projectile_moved[2], guest_boomerang_caught;
static uint16 launch_x, launch_y, last_x, last_y;
static int launch_slot;
static uint8 initial_magic;

static unsigned GuestFireFrame(void) {
  // Place both bombs before the first explosion can stun either player.
  return projectile->type == 7 ? 40 : kGuestFire;
}

// Host state frame both peers dump the dungeon background for.
enum { kDungeonDigestSeq = 150 };
enum { kDialogueOpenSeq = 82, kDialogueCloseSeq = 120 };
static bool guest_saw_dialogue_glyphs, guest_saw_dialogue_clear;
// Host state frame the host starts walking out (the guest walked before it).
enum { kHostWalkSeq = 290 };

static void TouchFile(const char *path) {
  if (path != NULL && path[0] != '\0') {
    FILE *f = fopen(path, "wb");
    if (f != NULL)
      fclose(f);
  }
}

static bool FileExists(const char *path) {
  if (path == NULL || path[0] == '\0')
    return false;
  FILE *f = fopen(path, "rb");
  if (f != NULL) {
    fclose(f);
    return true;
  }
  return false;
}

static void WaitFile(const char *path, int ms) {
  if (path == NULL || path[0] == '\0')
    return;
  for (int i = 0; i < ms; i++) {
    if (FileExists(path))
      return;
    SDL_Delay(1);
  }
}

static uint32 Digest(const void *p, size_t n) {
  const uint8 *b = (const uint8 *)p;
  uint32 h = 2166136261u;
  for (size_t i = 0; i < n; i++)
    h = (h ^ b[i]) * 16777619u;
  return h;
}

// Digest of the visible OAM entries (slot, position, tile, attr, size bits).
// Hidden entries are skipped: only what is drawn has to match.
static uint32 DigestOam(const Ppu *pp) {
  uint32 h = 2166136261u;
  for (int i = 0; i < 128; i++) {
    uint16 o0 = pp->oam[i * 2], o1 = pp->oam[i * 2 + 1];
    if ((o0 >> 8) == 0xf0)
      continue;
    int ext = (pp->oam[0x100 + (i >> 3)] >> (2 * (i & 7))) & 3;
    h = (h ^ (uint32)i) * 16777619u;
    h = (h ^ o0) * 16777619u;
    h = (h ^ o1) * 16777619u;
    h = (h ^ (uint32)ext) * 16777619u;
  }
  return h;
}

// Digest of the overworld BG2 ring tiles the current camera shows (the guest
// rebuilds only the visible window; the rest of the ring is irrelevant).
static uint32 DigestVisibleRing(const Ppu *pp) {
  const BgLayer *bg = &pp->bgLayer[1];
  const uint16 *ring = pp->vram + bg->tilemapAdr;
  int h = bg->hScroll, v = bg->vScroll;
  uint32 hash = 2166136261u;
  for (int y = v & ~7; y < v + 224; y += 8) {
    int dst_y = ((y & 0x100) ? 0x800 : 0) + ((y & 0xf8) << 2);
    for (int x = h & ~7; x < h + 256; x += 8) {
      int dst_x = ((x & 0x100) ? 0x400 : 0) + ((x & 0xf8) >> 3);
      uint16 t = ring[dst_y + dst_x];
      hash = (hash ^ (t & 0xff)) * 16777619u;
      hash = (hash ^ (t >> 8)) * 16777619u;
    }
  }
  return hash;
}

// Dump the parts of the background both peers must agree on. The animated
// tile window (0x3b00-0x3d00) cycles with the host's animation timer, so it is
// left out of the comparison.
static void WriteBackgroundDigest(Ppu *pp) {
  const char *path = getenv("ZELDA3_COOP_BGDIGEST");
  if (path == NULL || path[0] == '\0')
    return;
  FILE *f = fopen(path, "a");
  if (f == NULL)
    return;
  fprintf(f, "dungeon map=%08x chr=%08x chr2=%08x cg=%08x oam=%08x bg0=%x/%x/%d/%d/%d/%d bg1=%x/%d/%d/%d/%d\n",
          Digest(pp->vram, 0x2000 * 2),
          Digest(&pp->vram[0x2000], 0xb00 * 2),
          Digest(&pp->vram[0x3d00], 0x300 * 2),
          Digest(pp->cgram, sizeof(pp->cgram)),
          DigestOam(pp),
          pp->bgLayer[0].tilemapAdr, pp->bgLayer[0].tileAdr,
          pp->bgLayer[0].tilemapWider, pp->bgLayer[0].tilemapHigher,
          pp->bgLayer[0].hScroll, pp->bgLayer[0].vScroll,
          pp->bgLayer[1].tilemapAdr, pp->bgLayer[1].tilemapWider,
          pp->bgLayer[1].tilemapHigher, pp->bgLayer[1].hScroll,
          pp->bgLayer[1].vScroll);
  fclose(f);
}

static void WriteOverworldDigest(Ppu *pp) {
  const char *path = getenv("ZELDA3_COOP_BGDIGEST");
  if (path == NULL || path[0] == '\0')
    return;
  FILE *f = fopen(path, "a");
  if (f == NULL)
    return;
  // halfColor is omitted: the host toggles it every few frames (0x32/0x72),
  // so the two sides' capture frames do not have to agree on that bit.
  fprintf(f, "overworld ov=%x ring=%08x map16=%08x ovl=%08x cg=%08x oam=%08x "
             "anim=%08x cm=%x/%x/%x/%x/%x bg1=%x/%d/%d/%d/%d sc=%x\n",
          (unsigned)overlay_index,
          DigestVisibleRing(pp), Digest(dung_bg2, 0x1000 * 2),
          Digest(&pp->vram[0x1000], 0x1000 * 2),
          Digest(pp->cgram, sizeof(pp->cgram)),
          DigestOam(pp),
          Digest(g_ram + 0xa680, 0xc00),
          pp->screenEnabled[0], pp->screenEnabled[1], pp->mathEnabled,
          pp->addSubscreen, pp->subtractColor,
          pp->bgLayer[1].tilemapAdr, pp->bgLayer[1].tilemapWider,
          pp->bgLayer[1].tilemapHigher, pp->bgLayer[1].hScroll,
          pp->bgLayer[1].vScroll, pp->bgLayer[0].tilemapAdr);
  fclose(f);
}

// Packet kinds of coop_net.c's GamePacket header.
enum {
  kPacket_SnapshotRequest = 3,
  kPacket_SnapshotData = 4,
  kPacket_State = 6,
  kPacket_End = 8,
  kPacketHeader = 28,
};

// Drop two host snapshot chunks and duplicate a guest request, so the
// snapshot retransmit paths stay covered.
ssize_t __real_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags,
                      const struct sockaddr *addr, socklen_t addrlen) {
  uint32 kind = 0;
  uint8 reply = 0;
  if (len >= kPacketHeader) {
    memcpy(&kind, (const uint8 *)buf + 16, 4);
    reply = ((const uint8 *)buf)[27];
  }
  sends++;
  if (!guest && test_save_quit && kind == kPacket_End && !dropped_end) {
    dropped_end = true;
    return (ssize_t)len;
  }
  static int dropped;
  if (!guest && kind == kPacket_SnapshotData && reply == 1 && dropped < 2) {
    dropped++;
    return (ssize_t)len;
  }
  // Lose the first room context along with its state frame.
  if (!guest && kind == kPacket_State) {
    uint32 seq;
    memcpy(&seq, (const uint8 *)buf + 8, sizeof(seq));
    // Drop the frame that erases the dialogue. A later frame must clear it.
    if (!projectile && !test_carry && seq == kDialogueCloseSeq + 1)
      return (ssize_t)len;
    static bool dropped_room;
    if (!dropped_room) {
      dropped_room = true;
      return (ssize_t)len;
    }
  }
  if (guest && kind == kPacket_SnapshotRequest) {
    static int dup;
    if (dup++ == 0)
      __real_sendto(fd, buf, len, flags, addr, addrlen);
  }
  ssize_t r = __real_sendto(fd, buf, len, flags, addr, addrlen);
  if (guest && sends == 1)
    TouchFile(getenv("ZELDA3_COOP_SYNC"));
  return r;
}

LauncherOutcome __wrap_Launcher_Run(const LauncherConfig *config) {
  (void)config;
  guest = getenv("GUEST") != NULL;
  // One session per process: a guest that lost its host would otherwise wait
  // for a join response from a process that has already exited.
  static bool launched;
  if (launched)
    return (LauncherOutcome){.start_game = false};
  launched = true;
  return (LauncherOutcome){.start_game = true, .role = guest ? kSessionRole_Guest : kSessionRole_Host};
}

bool __real_Coop_Start(SessionRole role);
bool __wrap_Coop_Start(SessionRole role) {
  // The guest must send its first join request after the host's socket is
  // bound. Otherwise the host starts solo and can outrun the guest's retry.
  const char *host_ready = getenv("ZELDA3_COOP_HOST_READY");
  if (guest) {
    WaitFile(host_ready, 10000);
    return __real_Coop_Start(role);
  }
  bool ok = __real_Coop_Start(role);
  if (ok)
    TouchFile(host_ready);
  return ok;
}

// Reach the first controllable interior using the bundled reference inputs and
// seed the state the host streams from.
static void HostSetupTestState(void) {
  SaveLoadSlot(kSaveLoad_Replay, 256);
  for (int i = 0; i < 3440; i++)
    ZeldaRunFrame(0);
  PatchCommand('l');
  Coop_ResetPlayers();
  assert(main_module_index == 7 && submodule_index == 0);
  g_zenv.sram[0] = 0x5a;
  link_item_bow = link_item_boomerang = 1;
  link_num_arrows = 3;
  hud_cur_item = projectile && projectile->item ? projectile->item : 1;
  if (projectile) {
    link_item_hookshot = link_item_fire_rod = link_item_ice_rod = 1;
    link_item_bombs = 3;
    link_magic_power = initial_magic = 128;
    link_magic_consumption = 0;
    link_health_current = link_health_capacity;
    link_sword_type = 2;
    if (projectile->type == 12) {
      // The opening sequence disables sword controls before story progress.
      sram_progress_indicator = 1;
      link_direction_facing = 6;
    }
    if (projectile->type == 7) {
      // The opening bedspread otherwise occupies one of the two bomb slots.
      for (int i = 0; i < 2; i++)
        if (ancilla_type[i] == 0x20)
          ancilla_type[i] = 0;
    }
  }
  Hud_UpdateEquippedItem();
  memset(g_ram + 0xf0, 0, 12);
}

int __real_AncillaAdd_Arrow(uint8 type, uint8 facing, uint8 limit, uint16 x, uint16 y);
int __wrap_AncillaAdd_Arrow(uint8 type, uint8 facing, uint8 limit, uint16 x, uint16 y) {
  int slot = __real_AncillaAdd_Arrow(type, facing, limit, x, y);
  if (coop_guest_active && type == 9 && slot >= 0) {
    assert(!guest);
    assert(ancilla_type[slot] == 9);
    assert(ancilla_x_vel[slot] != 0 || ancilla_y_vel[slot] != 0);
    bow_shots[Coop_IsSimulatingGuest()]++;
    for (int i = 0; i < 5; i++)
      arrows_overlap |= i != slot && ancilla_type[i] == 9;
  }
  return slot;
}

static void ObserveProjectile(void) {
  if (guest || !projectile || !coop_guest_active)
    return;
  unsigned phase = Coop_StateTick();
  unsigned player = phase >= GuestFireFrame();
  unsigned occupied = 0;
  for (int i = 0; i < 10; i++) {
    if (ancilla_type[i] != projectile->type)
      continue;
    occupied |= 1u << i;
    uint16 x = ancilla_x_lo[i] | (ancilla_x_hi[i] << 8);
    uint16 y = ancilla_y_lo[i] | (ancilla_y_hi[i] << 8);
    if (!(projectile_slots & (1u << i))) {
      launches[player]++;
      launch_slot = i;
      launch_x = x;
      launch_y = y;
    } else if (i == launch_slot && launches[player] && (x != launch_x || y != launch_y)) {
      projectile_moved[player] = true;
    }
    if (i == launch_slot) {
      last_x = x;
      last_y = y;
    }
  }
  if (projectile->type == 5 && player && launches[1] && projectile_slots && !occupied) {
    CoopParty party = Coop_Party();
    assert(abs((int)party.guest_x - party.x) >= 24);
    // The previous position should be within one return step of the guest's
    // catch box and outside the host's catch box.
    assert(abs((int)last_x + 8 - party.guest_x - 8) <= 16);
    assert(abs((int)last_y + 8 - party.guest_y - 12) <= 20);
    assert(abs((int)last_x + 8 - party.x - 8) >= 16);
    guest_boomerang_caught = !flag_for_boomerang_in_place;
  }
  projectile_slots = occupied;
}

// Horizontal span the guest may use, as Coop_MoveGuest computes it: the
// 256-wide window plus the side space the host viewport renders.
static void GuestViewportBounds(int *left, int *right) {
  int extra_left, extra_right, extra_bottom;
  int side = (int)g_zenv.ppu->extraLeftRight;
  ZeldaGetPpuSideSpace(&extra_left, &extra_right, &extra_bottom);
  *left = -IntMin(IntMax(extra_left, 0), side);
  *right = 256 + IntMin(IntMax(extra_right, 0), side);
}

static bool carry_started;

static void CheckGuestCarry(void) {
  unsigned tick = Coop_StateTick();
  if (tick < 12)
    return;
  bool host_holding = (link_state_bits & 0x80) != 0;
  if (!carry_contested)
    assert(!host_holding);
  if (tick == 12 && carry_contested)
    link_direction_facing = 0;
  assert(Coop_EnterGuest());
  if (tick == 12) {
    if (!carry_contested)
      link_x_coord += 32;
    link_direction_facing = 0;
    if (carry_bomb) {
      link_item_bombs = 1;
      AncillaAdd_Bomb(7, 1);
      for (int i = 0; i < 5; i++) {
        if (ancilla_type[i] == 7)
          carry_slot = i;
      }
      assert(carry_slot >= 0);
    } else {
      Sprite_SpawnThrowableTerrain(0, link_x_coord, link_y_coord);
      for (int i = 0; i < 16; i++) {
        if (sprite_state[i] == 10)
          carry_slot = i;
      }
      assert(carry_slot >= 0);
      link_state_bits = 0x80;
      tile_action_index = 1;
      link_picking_throw_state = 1;
      some_animation_timer = 6;
      some_animation_timer_steps = 0;
      carry_started = true;
    }
  }
  if (carry_contested) {
    if (tick == 65) {
      assert(host_holding && !(link_state_bits & 0x80));
      assert(ancilla_K[carry_slot] == 3 && !ancilla_L[carry_slot]);
    }
    if (tick == 80)
      assert(!host_holding && !(link_state_bits & 0x80) && ancilla_L[carry_slot]);
    Coop_LeaveGuest();
    return;
  }
  if (carry_bomb && (link_state_bits & 0x80) && !carry_started)
    carry_started = true;
  if (tick == 65) {
    assert(carry_started && (link_state_bits & 0x80));
    assert(link_picking_throw_state == 0);
    assert(!carry_bomb ? sprite_state[carry_slot] == 10 : ancilla_K[carry_slot] == 3 && !ancilla_L[carry_slot]);
    uint16 x = carry_bomb ? Ancilla_GetX(carry_slot) : Sprite_GetX(carry_slot);
    assert(abs((int)x - link_x_coord) < 16);
  }
  if (tick == 80) {
    assert(carry_started && !(link_state_bits & 0x80));
    assert(!carry_bomb ? sprite_state[carry_slot] != 10 : ancilla_L[carry_slot] != 0);
  }
  Coop_LeaveGuest();
}

void __real_Coop_EndPlayers(void);
void __wrap_Coop_EndPlayers(void) {
  if (test_save_quit) {
    __real_Coop_EndPlayers();
    return;
  }
  if (test_carry) {
    CheckGuestCarry();
    __real_Coop_EndPlayers();
    return;
  }
  // Force an offscreen position before the host prepares the frame.
  bool displaced = Coop_StateTick() == 30;
  // A guest inside the wide side space must stay where it is. Retried until a
  // settled overworld frame, after both background digests were compared.
  bool wide = wide_check_pending && !wide_check_done &&
              main_module_index == 9 && !submodule_index;
  bool wide_placed = false;
  int wide_x = 0;
  if (displaced) {
    assert(Coop_EnterGuest());
    int left, right;
    GuestViewportBounds(&left, &right);
    link_x_coord = BG2HOFS_copy2 + right;
    Coop_LeaveGuest();
  } else if (wide) {
    if (!Coop_EnterGuest()) {
      wide = false;  // try again on the next settled frame
    } else {
      int left, right;
      GuestViewportBounds(&left, &right);
      int x = right > 256 ? right - 1 : left;
      assert(x < 0 || x >= 256);  // outside the 4:3 window
      wide_x = BG2HOFS_copy2 + x;
      link_x_coord = wide_x;
      link_y_coord = BG2VOFS_copy2 + 112;
      Coop_LeaveGuest();
      wide_placed = true;
    }
  }
  __real_Coop_EndPlayers();
  ObserveProjectile();
  if (displaced) {
    CoopParty party = Coop_Party();
    assert(party.guest_x == party.x && party.guest_y == party.y);
    assert(g_zenv.ppu->player2Count > 0);
  }
  if (wide && wide_placed) {
    CoopParty party = Coop_Party();
    if (party.guest_x == wide_x) {
      assert(party.guest_y == BG2VOFS_copy2 + 112);
      assert(g_zenv.ppu->player2Count > 0);
      wide_check_done = true;
    } else {
      // A re-arrival snaps the guest onto the host; retry on the next frame.
      assert(party.guest_x == party.x);
    }
  }
}

bool __real_Coop_Frame(uint16 *input);
static bool RunProjectileFrame(uint16 *input, const char *done_host, const char *done_guest) {
  unsigned phase = Coop_StateTick();
  if (!guest && phase == kProjectileEnd) {
    fprintf(stderr, "%s: host=%u guest=%u moved=%d/%d bombs=%u magic=%u\n",
            projectile->name, launches[0], launches[1],
            projectile_moved[0], projectile_moved[1], link_item_bombs, link_magic_power);
    TouchFile(done_host);
  }
  if (guest ? FileExists(done_host) : FileExists(done_guest)) {
    if (guest) {
      TouchFile(done_guest);
    } else {
      assert(launches[0] == 1 && launches[1] == 1);
      if (projectile->type == 7) {
        assert(link_item_bombs == 1);
      } else {
        assert(projectile_moved[0] && projectile_moved[1]);
      }
      if (projectile->type == 5)
        assert(guest_boomerang_caught);
      if (projectile->type == 2 || projectile->type == 11)
        assert(link_magic_power == initial_magic - 32);
    }
    SDL_Event quit = {.type = SDL_QUIT};
    SDL_PushEvent(&quit);
    return true;
  }
  unsigned fire = guest ? GuestFireFrame() : kHostFire;
  // The guest only sends controller input. The host owns all projectile state.
  *input = phase >= fire && phase < fire + 4 ? projectile->input : 0;
  if (guest && projectile->type == 5) {
    if (phase >= 120 && phase < 138)
      *input = 0x40;  // left, away from the host
    else if (phase >= 143 && phase < 145)
      *input = 0x10;  // face up before throwing
  }
  return __real_Coop_Frame(input);
}

static bool guest_host_menu;
static unsigned guest_pause_frames, guest_map_pause_frames;

void __real_CoopRender_ApplyPos(const CoopPos *pos);
void __wrap_CoopRender_ApplyPos(const CoopPos *pos) {
  if (test_save_quit) {
    assert(pos->module != 23 && pos->module > 4);
    saw_save_menu |= pos->module == 14 && pos->submodule == 11 &&
        pos->dialogue_update == kCoopDialogue_Show;
  }
  guest_host_menu = Coop_IsPausedMenu(pos->module, pos->submodule);
  if (guest_host_menu) {
    Ppu *ppu = g_zenv.ppu;
    uint32 oam = DigestOam(ppu);
    int x = ppu->bgLayer[1].hScroll, y = ppu->bgLayer[1].vScroll;
    __real_CoopRender_ApplyPos(pos);
    assert(DigestOam(ppu) == oam);
    assert(ppu->bgLayer[1].hScroll == x && ppu->bgLayer[1].vScroll == y);
    assert(ppu->mode == 1);
    if (pos->submodule == 1)
      guest_pause_frames++;
    else
      guest_map_pause_frames++;
  } else {
    __real_CoopRender_ApplyPos(pos);
  }
  if (pos->dialogue_update != kCoopDialogue_None) {
    assert(memcmp(g_zenv.vram + kCoop_DialogueMapAddr, pos->dialogue_map,
                  sizeof(pos->dialogue_map)) == 0);
    if (pos->dialogue_update == kCoopDialogue_Show) {
      assert(memcmp(g_zenv.vram + kCoop_DialogueGlyphAddr, pos->dialogue_glyphs,
                    sizeof(pos->dialogue_glyphs)) == 0);
      for (int i = 0; i < kCoop_DialogueGlyphWords; i++)
        guest_saw_dialogue_glyphs |= pos->dialogue_glyphs[i] != 0;
    } else {
      guest_saw_dialogue_clear = true;
    }
  }
}

bool __wrap_Coop_Frame(uint16 *input) {
  static unsigned tick, arrival, ow_tick, world_map_tick, wide_map_tick;
  static bool saw_map_exit, saw_native_inventory;
  static unsigned host_pause_frames, host_map_pause_frames;
  static uint8 paused_frame_counter, paused_submodule;
  static CoopParty paused_party;
  static uint16 guest_start_x, guest_start_y;
  static bool guest_seen, guest_moved, dungeon_digest, restored_digest, host_walk;
  const char *done_host = getenv("ZELDA3_COOP_DONE_HOST");
  const char *done_guest = getenv("ZELDA3_COOP_DONE_GUEST");

  if (!tick) {
    test_save_quit = getenv("ZELDA3_COOP_SAVE_QUIT") != NULL;
    const char *carry = getenv("ZELDA3_COOP_CARRY");
    test_carry = carry != NULL;
    carry_contested = carry && !strcmp(carry, "contested-bomb");
    carry_bomb = carry_contested || (carry && !strcmp(carry, "bomb"));
    const char *name = getenv("ZELDA3_COOP_PROJECTILE");
    if (name) {
      for (int i = 0; i < countof(kProjectileTests); i++)
        if (!strcmp(name, kProjectileTests[i].name))
          projectile = &kProjectileTests[i];
      assert(projectile);
    }
    // A guest loads the host's live snapshot before its first frame, so the
    // host's live SRAM is already visible in the guest's copy.
    assert(g_zenv.sram[0] == (guest ? 0x5a : 42));
    ZeldaWriteSram();
    if (guest) {
      // The guest never simulates the world.
      assert(Coop_IsRenderOnlyGuest());
      assert(main_module_index == 7 && submodule_index == 0);
    } else {
      HostSetupTestState();
      // Wait for the guest's join request so both loops start together.
      WaitFile(getenv("ZELDA3_COOP_SYNC"), 10000);
    }
  }

  if (test_save_quit) {
    assert(tick < 240);
    if (!guest && tick == 12) {
      sram_progress_indicator = 1;
      DisplaySelectMenu();
    }
    if (!guest && tick == 100) {
      assert(main_module_index == 14 && submodule_index == 11);
      choice_in_multiselect_box = 1;
      text_render_state = 4;
    }
    if (!guest && tick == 140) {
      assert(main_module_index == 0 && dropped_end && !coop_guest_active);
      assert(FileExists(done_guest));
      SDL_Event quit = {.type = SDL_QUIT};
      SDL_PushEvent(&quit);
      return true;
    }
    *input = 0;
    unsigned start = SDL_GetTicks();
    bool ok = __real_Coop_Frame(input);
    if (!ok) {
      assert(guest && saw_save_menu && SDL_GetTicks() - start < 1500);
      TouchFile(done_guest);
    }
    tick++;
    return ok;
  }

  if (projectile) {
    tick++;
    return RunProjectileFrame(input, done_host, done_guest);
  }
  if (test_carry) {
    unsigned phase = Coop_StateTick();
    if (phase >= 95) {
      SDL_Event quit = {.type = SDL_QUIT};
      SDL_PushEvent(&quit);
      return true;
    }
    bool press_a = guest ? (carry_bomb && phase >= 24 && phase <= 27) ||
                           (phase >= 70 && phase <= 73) : phase >= 60 && phase <= 63;
    if (carry_contested)
      press_a = !guest && phase >= 70 && phase <= 73;
    *input = press_a ? 0x100 : 0;
    bool ok = __real_Coop_Frame(input);
    if (ok && carry_contested && !guest && phase == 24) {
      // Give both players an A edge in the same simulation tick.
      assert(Coop_EnterGuest());
      filtered_joypad_L |= kJoypadL_A;
      Coop_LeaveGuest();
      filtered_joypad_L |= kJoypadL_A;
    }
    tick++;
    return ok;
  }

  if (!guest && Coop_StateTick() == kDialogueOpenSeq) {
    dialogue_message_index = 0x17;
    Main_ShowTextMessage();
  }
  if (!guest && Coop_StateTick() == kDialogueCloseSeq) {
    assert(main_module_index == 14 && submodule_index == 2);
    text_render_state = 4; // Run the ordinary dialogue cleanup on the next frame.
  }

  SDL_Event quit = {.type = SDL_QUIT};
  // Both peers dump the dungeon background for the same host frame: the two
  // processes run at different speeds, so key the capture on the host's state
  // sequence instead of local ticks.
  if (!dungeon_digest && Coop_StateTick() >= kDungeonDigestSeq) {
    dungeon_digest = true;
    WriteBackgroundDigest(g_zenv.ppu);
    if (!guest) {
      assert(bow_shots[0] == 1 && bow_shots[1] == 1);
      assert(arrows_overlap);
      assert(link_num_arrows == 1);
    }
    if (guest) {
      assert(guest_saw_dialogue_glyphs && guest_saw_dialogue_clear);
      // The guest rebuilt the room locally and draws only the two players.
      assert(CoopRender_RoomLoaded());
      assert(g_zenv.ppu->player2Count > 0);
    }
  }
  // Compare the map after the temporary tile change has been undone.
  if (!restored_digest && Coop_StateTick() >= kDungeonDigestSeq + 3) {
    restored_digest = true;
    const char *path = getenv("ZELDA3_COOP_BGDIGEST");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (f) {
      fprintf(f, "restored tile=%04x\n", g_zenv.ppu->vram[0x1234 / 2]);
      fclose(f);
    }
  }
  if (!guest && Coop_StateTick() == kDungeonDigestSeq)
    g_zenv.ppu->vram[0x1234 / 2] ^= 0x0001;
  if (!guest && tick >= 6) {
    // A moving enemy sprite on the host (OAM slot 60): the guest must draw it.
    OamEnt *e = &oam_buf[60];
    e->x = (uint8)(0x40 + (tick & 0x1f));
    e->y = 0x50;
    e->charnum = 0x02;
    e->flags = 0x30;
  }
  if (!guest && tick == 6) {
    // Dynamic background change on the host (like a door/torch tile): it must
    // be streamed as a patch and applied by the guest before the digest below.
    g_zenv.ppu->vram[0x1234 / 2] ^= 0x0001;
  }
  Ppu *ppu = g_zenv.ppu;
  if (!world_map_tick && ppu->mode == 7 && ppu->brightness == 15)
    world_map_tick = tick;
  if (!wide_map_tick && world_map_tick && ppu->mode == 7 &&
      g_zenv.dma->channel[6].aAdr == 0xbdcf)
    wide_map_tick = tick;
  if (world_map_tick && ppu->mode == 1 && ppu->brightness == 15)
    saw_map_exit = true;
  if (guest) {
    // Once the guest has loaded the overworld screen, let it settle and dump
    // its overworld background too.
    if (!ow_tick && main_module_index == 9)
      ow_tick = tick;
    if (ow_tick && tick == ow_tick + 30)
      WriteOverworldDigest(g_zenv.ppu);
    if (FileExists(done_host)) {
      assert(ow_tick != 0 && guest_pause_frames > 10 && guest_map_pause_frames > 10);
      TouchFile(done_guest);
      SDL_PushEvent(&quit);
      tick++;
      return true;
    }
  } else {
    // The guest walked to the dungeon exit before the host moved: its
    // transition attempts must have been refused, so the party is still here.
    if (!host_walk && Coop_StateTick() >= kHostWalkSeq) {
      host_walk = true;
      assert(coop_guest_transition_rejects > 0);
      assert(main_module_index == 7 && submodule_index == 0);
    }
    if (!guest_seen) {
      CoopParty p = Coop_Party();
      if (p.guest_x || p.guest_y) {
        guest_seen = true;
        guest_start_x = p.guest_x;
        guest_start_y = p.guest_y;
      }
    } else if (!guest_moved) {
      CoopParty p = Coop_Party();
      guest_moved = p.guest_x != guest_start_x || p.guest_y != guest_start_y;
    }
    if (!arrival && main_module_index == 9 && !submodule_index && g_zenv.ppu->player2Count)
      arrival = tick;
    if (arrival && tick == arrival + 60)
      WriteOverworldDigest(g_zenv.ppu);
    // After both digests and the host's menus, place the guest in the wide
    // side space on the next settled overworld frame.
    if (arrival && tick >= arrival + 300)
      wide_check_pending = true;
    if (Coop_HostMenuPaused()) {
      CoopParty party = Coop_Party();
      if (paused_submodule != submodule_index) {
        paused_submodule = submodule_index;
        paused_frame_counter = frame_counter;
        paused_party = party;
      }
      if (submodule_index == 1)
        host_pause_frames++;
      else
        host_map_pause_frames++;
      assert(frame_counter == paused_frame_counter);
      assert(party.x == paused_party.x && party.y == paused_party.y);
      assert(party.guest_x == paused_party.guest_x && party.guest_y == paused_party.guest_y);
      assert(!CoopMenu_IsOpen());
      saw_native_inventory |= submodule_index == 1 && overworld_map_state == 4;
    }
    if (arrival && tick == arrival + 355) {
      assert(saw_native_inventory && host_pause_frames > 10);
      assert(host_map_pause_frames > 10 && wide_map_tick != 0 && saw_map_exit);
      assert(Coop_Party().host_item == 1 && Coop_Party().guest_item == 2);
      assert(wide_check_done);
      TouchFile(done_host);
    }
    if (FileExists(done_guest)) {
      assert(guest_moved);
      assert(arrival != 0);
      SDL_PushEvent(&quit);
      tick++;
      return true;
    }
  }
  assert(tick < 900);

  // Walk out of the dungeon (left, diagonal, down) into the overworld.
  // Transitions are host-only: first only the guest walks and is held at the
  // dungeon exit (the host must stay in the room), then only the host walks
  // and its exit moves the party to the overworld screen.
  unsigned phase = Coop_StateTick();
  uint16 direction = 0;
  if (main_module_index == 7) {
    if (phase >= kHostWalkSeq) {
      if (!guest) {
        unsigned p = phase - kHostWalkSeq;
        direction = p < 14 ? 0x40 : p < 20 ? 0x60 : 0x20;
      }
    } else if (phase >= kDungeonDigestSeq + 4 && guest) {
      unsigned p = phase - (kDungeonDigestSeq + 4);
      direction = p < 14 ? 0x40 : p < 20 ? 0x60 : 0x20;
    }
  }
  bool check_menu = false;
  if (guest && ow_tick) {
    switch (tick - ow_tick) {
    case 37: direction = 8; check_menu = true; break;
    case 39: direction = 0x20; check_menu = true; break;
    case 41: direction = 0x100; check_menu = true; break;
    case 45: direction = 1; break;
    case 48: direction = 0x200; check_menu = true; break;
    case 52: direction = 1; break;
    }
  }
  if (!guest && arrival) {
    switch (tick - arrival) {
    case 78: case 115: direction = 8; break;  // original inventory opens and closes with Start
    case 152: case 225: case 290:
      direction = 0x200;  // Open, zoom out, then close the original host map.
      break;
    }
  }
  // Fire the second arrow while the first is still in flight.
  if ((!guest && phase >= 5 && phase < 8) ||
      (guest && phase >= 39 && phase < 43))
    direction = 2;  // Y
  *input = guest && guest_host_menu ? 0x10 : direction;
  bool ok = __real_Coop_Frame(input);
  if (check_menu) {
    assert(CoopMenu_IsOpen());
    assert(main_module_index == 9 && submodule_index == 0);
    static ScreenPixel menu_pixels[256 * 224];
    CoopMenu_Draw((uint8 *)menu_pixels, 256 * sizeof(ScreenPixel), 256, 224);
  }
  tick++;
  return ok;
}

