// Run two real Linux game loops with scripted inputs and isolated save folders.
#include <SDL.h>
#include <assert.h>
#include <stdio.h>
#include <sys/socket.h>
#include "src/launcher.h"
#include "src/coop.h"
#include "src/zelda_rtl.h"
#include "src/variables.h"
#include "src/hud.h"
#include "snes/ppu.h"

static bool guest;
static unsigned sends;

static void TouchFile(const char *path) {
  if (path != NULL && path[0] != '\0') {
    FILE *f = fopen(path, "wb");
    if (f != NULL)
      fclose(f);
  }
}

static void WaitFile(const char *path, int ms) {
  if (path == NULL || path[0] == '\0')
    return;
  for (int i = 0; i < ms; i++) {
    FILE *f = fopen(path, "rb");
    if (f != NULL) {
      fclose(f);
      return;
    }
    SDL_Delay(1);
  }
}

// Drop two host snapshot chunks. Duplicate a guest request.
ssize_t __real_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags,
                      const struct sockaddr *addr, socklen_t addrlen) {
  sends++;
  if (!guest && (sends == 5 || sends == 39))
    return len;
  if (guest && sends == 27)
    __real_sendto(fd, buf, len, flags, addr, addrlen);
  ssize_t r = __real_sendto(fd, buf, len, flags, addr, addrlen);
  if (guest && sends == 1)
    TouchFile(getenv("ZELDA3_COOP_SYNC"));
  return r;
}

LauncherOutcome __wrap_Launcher_Run(const LauncherConfig *config) {
  (void)config;
  guest = getenv("GUEST") != NULL;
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

bool __real_Coop_Frame(uint16 *input);
bool __wrap_Coop_Frame(uint16 *input) {
  static unsigned tick;
  static uint16 initial_x, arrival_x, arrival_y;
  static unsigned arrival;
  if (!tick) {
    // A guest loads the host's live snapshot before its first frame. The host
    // marks its live SRAM after its replay so the snapshot transfer is visible.
    assert(g_zenv.sram[0] == (guest ? 0x5a : 42));
    ZeldaWriteSram();
    // Reach the first controllable interior using the bundled reference inputs.
    SaveLoadSlot(kSaveLoad_Replay, 256);
    for (int i = 0; i < 3440; i++)
      ZeldaRunFrame(0);
    PatchCommand('l');
    Coop_ResetPlayers();
    assert(main_module_index == 7 && submodule_index == 0);
    if (!guest)
      g_zenv.sram[0] = 0x5a;
    link_item_bow = link_item_boomerang = 1;
    hud_cur_item = 1;
    Hud_UpdateEquippedItem();
    memset(g_ram + 0xf0, 0, 12);
    initial_x = link_x_coord;
  }
  // The host starts solo now. In the test, wait for the guest to be ready so
  // the first safe-point join lands on the same test tick as the host.
  if (!guest && tick == 0)
    WaitFile(getenv("ZELDA3_COOP_SYNC"), 10000);
  if (tick == 12) {
    assert(g_zenv.ppu->player2Count >= 2);
    assert(hud_cur_item == 1);
    assert(link_x_coord == initial_x);
    assert(Coop_EnterGuest());
    fprintf(stderr,"guest %u -> %u, item %d\n",initial_x,link_x_coord,hud_cur_item);
    assert(link_x_coord != initial_x);
    assert(hud_cur_item == 2);
    Coop_LeaveGuest();
  }
  if (!arrival && main_module_index == 9 && !submodule_index && g_zenv.ppu->player2Count) {
    arrival = tick;
    arrival_x = link_x_coord;
    arrival_y = link_y_coord;
    assert(Coop_EnterGuest());
    assert(arrival_x == link_x_coord && arrival_y == link_y_coord && hud_cur_item == 2);
    Coop_LeaveGuest();
    assert(hud_cur_item == 1);
  }
  assert(tick < 300);
  uint16 direction = tick < 14 ? 0x40 : tick < 20 ? 0x60 : 0x20;
  if (arrival && tick - arrival == 5) {
    CoopParty party = Coop_Party();
    assert(party.guest_x == arrival_x && party.guest_y == arrival_y);
    direction = 0;
  }
  *input = guest ? direction | (tick == 3 ? 1 << 11 : 0) : 0;
  bool ok = __real_Coop_Frame(input);
  if (arrival && tick - arrival == 22) {
    CoopParty party = Coop_Party();
    assert(party.guest_y != party.y && party.guest_item == 2 && party.host_item == 1);
    assert(sends >= 39);
    SDL_Event quit = {.type=SDL_QUIT};
    SDL_PushEvent(&quit);
  }
  tick++;
  return ok;
}
