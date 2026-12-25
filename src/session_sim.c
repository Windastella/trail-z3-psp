// Linux test provider for the launcher. It simulates a nearby peer so every
// lobby state can be exercised without PSP Ad Hoc hardware.
#include "session.h"

#ifndef PSP

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SessionPeer s_local;
static SessionPeer s_remote;
static SessionPeer s_hosts[kSessionMaxHosts];
static int s_host_count;
static SessionRole s_role;
static bool s_advertising;
static bool s_guest_joined;
static bool s_guest_blocked;
static bool s_start_sent;
static bool s_start_acked;
static bool s_host_started;
static int s_host_phase;
static uint32 s_phase_ms;
static uint32 s_connect_ms;
static uint32 s_start_ms;
static uint32 s_ready_ms;
static uint32 s_events;
static char s_error[128];
static SessionConnectState s_connect_state;

static uint32 NowMs(void) { return SDL_GetTicks(); }

static void Sim_ResetSession(void) {
  memset(&s_remote, 0, sizeof(s_remote));
  s_role = kSessionRole_None;
  s_advertising = false;
  s_guest_joined = false;
  s_guest_blocked = false;
  s_start_sent = false;
  s_start_acked = false;
  s_host_started = false;
  s_host_phase = 0;
  s_phase_ms = NowMs();
  s_events = 0;
  s_error[0] = '\0';
  s_connect_state = kSessionConnect_Idle;
}

static bool Sim_HostStart(const char *name, char *err, size_t err_size) {
  Sim_ResetSession();
  s_role = kSessionRole_Host;
  s_advertising = true;
  memset(&s_local, 0, sizeof(s_local));
  s_local.id = 1;
  snprintf(s_local.name, sizeof(s_local.name), "%s", name != NULL && name[0] ? name : "Zelda3 PSP");
  s_local.ready = true;
  s_host_phase = 0;
  s_phase_ms = NowMs();
  (void)err;
  (void)err_size;
  return true;
}

static void Sim_HostStop(void) { Sim_ResetSession(); }

static void Sim_HostSendStart(void) {
  if (s_role == kSessionRole_Host && s_guest_joined) {
    s_start_sent = true;
    s_start_ms = NowMs();
  }
}

static void Sim_HostReopenSlot(void) {
  if (s_role != kSessionRole_Host)
    return;
  memset(&s_remote, 0, sizeof(s_remote));
  s_guest_joined = false;
  s_start_sent = false;
  s_start_acked = false;
  s_advertising = true;
  s_host_phase = 0;
  s_phase_ms = NowMs();
}

static bool Sim_GuestReady(void) {
  return s_role == kSessionRole_Guest ? s_local.ready : s_remote.ready;
}

static void Sim_SetGuestReady(bool ready) {
  if (s_role != kSessionRole_Guest)
    return;
  s_local.ready = ready;
  s_ready_ms = NowMs();
  if (!ready)
    s_host_started = false;
}

static void Sim_GuestAckStart(void) {}

static bool Sim_ScanStart(char *err, size_t err_size) {
  Sim_ResetSession();
  s_connect_state = kSessionConnect_Scanning;
  s_phase_ms = NowMs();
  s_host_count = 0;
  (void)err;
  (void)err_size;
  return true;
}

static void Sim_ScanStop(void) {
  if (s_connect_state == kSessionConnect_Scanning)
    s_connect_state = kSessionConnect_Idle;
}

static SessionConnectState Sim_ConnectState(void) { return s_connect_state; }

static int Sim_GetHosts(SessionPeer *out, int max_hosts) {
  int n = s_host_count < max_hosts ? s_host_count : max_hosts;
  if (out != NULL)
    memcpy(out, s_hosts, sizeof(SessionPeer) * (size_t)n);
  return n;
}

static bool Sim_ConnectToHost(uint32 id, char *err, size_t err_size) {
  int found = -1;
  for (int i = 0; i < s_host_count; i++) {
    if (s_hosts[i].id == id) {
      found = i;
      break;
    }
  }
  if (found < 0) {
    snprintf(s_error, sizeof(s_error), "That game is no longer available.");
    if (err) snprintf(err, err_size, "%s", s_error);
    return false;
  }
  s_remote = s_hosts[found];
  s_remote.ready = false;
  memset(&s_local, 0, sizeof(s_local));
  s_local.id = 2;
  snprintf(s_local.name, sizeof(s_local.name), "Player (sim)");
  s_local.ready = false;
  s_role = kSessionRole_Guest;
  s_connect_state = kSessionConnect_Connecting;
  s_connect_ms = NowMs();
  s_events = 0;
  s_error[0] = '\0';
  (void)err;
  (void)err_size;
  return true;
}

static void Sim_CancelConnect(void) { Sim_ResetSession(); }

static void Sim_Leave(void) {
  int count = s_host_count;
  SessionPeer hosts[kSessionMaxHosts];
  memcpy(hosts, s_hosts, sizeof(hosts));
  Sim_ResetSession();
  s_host_count = count;
  memcpy(s_hosts, hosts, sizeof(hosts));
}

static const SessionPeer *Sim_LocalPeer(void) { return &s_local; }
static const SessionPeer *Sim_RemotePeer(void) { return &s_remote; }
static const char *Sim_Error(void) { return s_error; }

static void Sim_ToggleGuest(void) {
  if (s_role != kSessionRole_Host)
    return;
  if (s_guest_joined) {
    memset(&s_remote, 0, sizeof(s_remote));
    s_guest_joined = false;
    s_guest_blocked = true;
    s_advertising = true;
    s_start_sent = false;
    s_start_acked = false;
    s_host_phase = 0;
    s_events |= kSessionEvent_GuestLeft;
  } else {
    s_guest_blocked = false;
    s_advertising = true;
    s_host_phase = 0;
    s_phase_ms = NowMs() - 2000;
  }
}

static uint32 Sim_Poll(void) {
  uint32 now = NowMs();

  if (s_connect_state == kSessionConnect_Scanning && now - s_phase_ms >= 700) {
    const char *no_hosts = getenv("ZELDA3_SIM_NO_HOSTS");
    s_host_count = 0;
    if (no_hosts == NULL || no_hosts[0] == '\0') {
      memset(&s_hosts[0], 0, sizeof(s_hosts[0]));
      s_hosts[0].id = 0x1001;
      snprintf(s_hosts[0].name, sizeof(s_hosts[0].name), "Nearby PSP");
      memset(&s_hosts[1], 0, sizeof(s_hosts[1]));
      s_hosts[1].id = 0x1002;
      snprintf(s_hosts[1].name, sizeof(s_hosts[1].name), "Kakariko PSP");
      s_host_count = 2;
    }
    s_connect_state = kSessionConnect_Results;
  }

  if (s_role == kSessionRole_Host) {
    if (s_advertising && !s_guest_joined && !s_guest_blocked && s_host_phase == 0 && now - s_phase_ms >= 900) {
      memset(&s_remote, 0, sizeof(s_remote));
      s_remote.id = 0x2001;
      snprintf(s_remote.name, sizeof(s_remote.name), "Player 2 (sim)");
      s_remote.ready = false;
      s_guest_joined = true;
      s_advertising = false;
      s_host_phase = 1;
      s_phase_ms = now;
      s_events |= kSessionEvent_GuestJoined;
    }
    if (s_guest_joined && !s_remote.ready && s_host_phase == 1 && now - s_phase_ms >= 700) {
      s_remote.ready = true;
      s_host_phase = 2;
      s_phase_ms = now;
      s_events |= kSessionEvent_GuestReady;
    }
    if (s_start_sent && !s_start_acked && now - s_start_ms >= 500) {
      s_start_acked = true;
      s_events |= kSessionEvent_StartAcked;
    }
  } else if (s_role == kSessionRole_Guest) {
    if (s_connect_state == kSessionConnect_Connecting && now - s_connect_ms >= 700) {
      s_connect_state = kSessionConnect_Connected;
      s_connect_ms = now;
      s_events = 0;
    }
    if (s_connect_state == kSessionConnect_Connected && s_local.ready && !s_host_started && now - s_ready_ms >= 1200) {
      s_host_started = true;
      s_events |= kSessionEvent_HostStarted;
    }
  }

  uint32 events = s_events;
  s_events = 0;
  return events;
}

static const SessionProvider kSimProvider = {
  Sim_HostStart,
  Sim_HostStop,
  Sim_HostSendStart,
  Sim_HostReopenSlot,
  Sim_Poll,
  Sim_GuestReady,
  Sim_SetGuestReady,
  Sim_GuestAckStart,
  Sim_ScanStart,
  Sim_ScanStop,
  Sim_ConnectState,
  Sim_GetHosts,
  Sim_ConnectToHost,
  Sim_CancelConnect,
  Sim_Leave,
  Sim_LocalPeer,
  Sim_RemotePeer,
  Sim_Error,
  Sim_ToggleGuest,
};

const SessionProvider *Session_GetPlatformProvider(void) {
  return &kSimProvider;
}

#endif  // !PSP

