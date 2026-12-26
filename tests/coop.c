// Host-authoritative co-op harness (COOP_HOST_AUTHORITY.md). Runs two real
// Linux game loops: the host simulates and streams its render state, the guest
// only renders it. Both log a pixel hash per state tick, and tests/coop.sh
// compares them.
#include <SDL.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include "src/launcher.h"
#include "src/coop.h"
#include "src/zelda_rtl.h"
#include "src/variables.h"
#include "src/hud.h"
#include "snes/ppu.h"

static bool guest;
static unsigned sends;
static FILE *frame_log;
static unsigned logged_frames;

static void TouchFile(const char *path) {
  if (path != NULL && path[0] != '\0') {
    FILE *f = fopen(path, "wb");
    if (f != NULL)
      fclose(f);
  }
}

static void WriteFile(const char *path, const char *text) {
  if (path != NULL && path[0] != '\0') {
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
      fputs(text, f);
      fclose(f);
    }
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

// Packet kinds and reply flag of coop_net.c's GamePacket header.
enum {
  kPacket_SnapshotRequest = 3,
  kPacket_SnapshotData = 4,
  kPacketHeader = 28,
};

// Drop two host snapshot chunks and duplicate a guest request, so the
// retransmit paths stay covered.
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
  static int dropped;
  if (!guest && kind == kPacket_SnapshotData && reply == 1 && dropped < 2) {
    dropped++;
    return (ssize_t)len;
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

// Hash of the PPU output for the frame that was just drawn. The rendered area
// is the 256 columns plus the extended side columns both peers render.
static uint32 HashFrame(const uint8 *pixels, size_t pitch, uint32 render_flags) {
  int height = (render_flags & kPpuRenderFlags_Height240) ? 240 : 224;
  int width = 256 + 2 * (int)g_zenv.ppu->extraLeftRight;
  uint32 h = 2166136261u;
  for (int y = 0; y < height; y++) {
    const uint32 *row = (const uint32 *)(pixels + pitch * (size_t)y);
    for (int x = 0; x < width; x++)
      h = (h ^ row[x]) * 16777619u;
  }
  return h;
}

void __real_ZeldaDrawPpuFrame(uint8 *pixel_buffer, size_t pitch, uint32 render_flags);
void __wrap_ZeldaDrawPpuFrame(uint8 *pixel_buffer, size_t pitch, uint32 render_flags) {
  __real_ZeldaDrawPpuFrame(pixel_buffer, pitch, render_flags);
  if (frame_log == NULL) {
    const char *path = getenv("ZELDA3_COOP_FRAMES");
    if (path != NULL && path[0] != '\0')
      frame_log = fopen(path, "w");
  }
  if (frame_log != NULL) {
    fprintf(frame_log, "%u %08x\n", (unsigned)Coop_StateTick(),
            HashFrame(pixel_buffer, pitch, render_flags));
    if (++logged_frames % 32 == 0)
      fflush(frame_log);
  }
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
  hud_cur_item = 1;
  Hud_UpdateEquippedItem();
  memset(g_ram + 0xf0, 0, 12);
}

bool __real_Coop_Frame(uint16 *input);
bool __wrap_Coop_Frame(uint16 *input) {
  static unsigned tick, arrival;
  static uint16 guest_start_x, guest_start_y;
  static bool guest_seen, guest_moved;
  const char *done_host = getenv("ZELDA3_COOP_DONE_HOST");
  const char *done_guest = getenv("ZELDA3_COOP_DONE_GUEST");

  if (!tick) {
    // A guest loads the host's live snapshot before its first frame, so the
    // host's live SRAM is already visible in the guest's copy.
    assert(g_zenv.sram[0] == (guest ? 0x5a : 42));
    ZeldaWriteSram();
    if (guest) {
      // The guest never simulates: everything it has is the host's snapshot.
      assert(Coop_IsRenderOnlyGuest());
      assert(main_module_index == 7 && submodule_index == 0);
    } else {
      HostSetupTestState();
      // Wait for the guest's join request so both loops start together.
      WaitFile(getenv("ZELDA3_COOP_SYNC"), 10000);
    }
  }

  SDL_Event quit = {.type = SDL_QUIT};
  if (guest) {
    if (FileExists(done_host)) {
      // The guest's render state must have caught up with the host's.
      assert(Coop_StateSynced());
      TouchFile(done_guest);
      SDL_PushEvent(&quit);
      tick++;
      return true;
    }
  } else if (FileExists(done_guest)) {
    assert(guest_moved);
    assert(arrival != 0);
    SDL_PushEvent(&quit);
    tick++;
    return true;
  }
  assert(tick < 600);

  if (!guest) {
    // Host: stand still and let the guest's input drive the shared world.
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
    // The guest walks out of the dungeon; the host's simulation follows and
    // the guest must render the new room.
    if (!arrival && main_module_index == 9 && !submodule_index && g_zenv.ppu->player2Count) {
      arrival = tick;
      char buf[32];
      snprintf(buf, sizeof(buf), "%u", tick);
      WriteFile(getenv("ZELDA3_COOP_ARRIVED"), buf);
      fprintf(stderr, "host reached the overworld at tick %u\n", tick);
    }
    if (arrival && tick >= arrival + 60)
      TouchFile(done_host);
  }

  // Direction phases keyed by the streamed state tick so both peers agree on
  // when the guest changes direction.
  unsigned phase = guest ? Coop_StateTick() : tick;
  uint16 direction = phase < 14 ? 0x40 : phase < 20 ? 0x60 : 0x20;
  *input = guest ? direction : 0;
  bool ok = __real_Coop_Frame(input);
  tick++;
  return ok;
}

