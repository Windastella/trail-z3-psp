// PSP Ad Hoc session provider for the connection launcher.
#include "../../coop.h"

#ifdef PSP

#include <SDL.h>
#include <pspnet.h>
#include <pspnet_adhoc.h>
#include <pspnet_adhocctl.h>
#include <pspwlan.h>
#include <psputility_netmodules.h>
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>

enum {
  kAdhocPort = 0x5A33,
  kPktMagic = 0x5A335031u,
  kPktProtocol = 3,
  kGroupPrefixLen = 2,
};

enum {
  kPkt_Hello = 1,
  kPkt_Welcome,
  kPkt_Full,
  kPkt_Ready,
  kPkt_Start,
  kPkt_StartAck,
  kPkt_Leave,
};

typedef struct AdhocPacket {
  uint32 magic;
  uint16 protocol;
  uint8 type, role, ready, pad;
  char name[kSessionMaxName];
  uint32 extra;
} AdhocPacket;

static struct productStruct s_product;
static bool s_net_inited;
static unsigned char s_mac[6];
static const unsigned char kBroadcastMac[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static int s_pdp = -1, s_game_pdp = -1;
static uint32 s_game_id, s_last_start, s_last_ready;
static char s_group[9];
static SessionPeer s_local;
static SessionPeer s_remote;
static SessionRole s_role;
static bool s_advertising;
static bool s_guest_connected;
static bool s_start_sent;
static bool s_start_acked;
static bool s_game_started;
static bool s_adhoc_joined;
static unsigned char s_remote_mac[6];
static SessionPeer s_hosts[kSessionMaxHosts];
static unsigned char s_host_mac[kSessionMaxHosts][6];
static SceNetAdhocctlScanInfo s_host_info[kSessionMaxHosts];
static int s_host_count;
static uint32 s_events;
static char s_error[128];
static SessionConnectState s_connect_state;
static bool s_join_pending;
static uint32 s_phase_ms;
static uint32 s_scan_ms;
static uint32 s_start_ms;
static uint32 s_join_start_ms;
static uint32 s_guest_join_ms;

static void PspLeave(void);

static uint32 NowMs(void) { return SDL_GetTicks(); }

static bool SetErr(char *err, size_t err_size, const char *msg) {
  snprintf(s_error, sizeof(s_error), "%s", msg);
  if (err != NULL && err_size != 0)
    snprintf(err, err_size, "%s", msg);
  return false;
}

static bool EnsureNetInit(char *err, size_t err_size) {
  if (s_net_inited)
    return true;
  sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
  sceUtilityLoadNetModule(PSP_NET_MODULE_ADHOC);
  int r = sceNetInit(0x10000, 0x20, 0x1000, 0x20, 0x1000);
  if (r < 0)
    return SetErr(err, err_size, "Could not start networking. Check that WLAN is enabled.");
  r = sceNetAdhocInit();
  if (r < 0) {
    sceNetTerm();
    return SetErr(err, err_size, "Could not initialize Ad Hoc networking.");
  }
  memset(&s_product, 0, sizeof(s_product));
  memcpy(s_product.product, "ZELD30001", sizeof(s_product.product));
  r = sceNetAdhocctlInit(0x4000, 0x30, &s_product);
  if (r < 0) {
    sceNetAdhocTerm();
    sceNetTerm();
    return SetErr(err, err_size, "Could not initialize Ad Hoc control. Check that WLAN is enabled.");
  }
  if (sceWlanGetEtherAddr(s_mac) < 0) {
    sceNetAdhocctlTerm();
    sceNetAdhocTerm();
    sceNetTerm();
    return SetErr(err, err_size, "Could not read the PSP WLAN address.");
  }
  s_net_inited = true;
  return true;
}

static void ClosePdp(void) {
  if (s_game_pdp >= 0) {
    sceNetAdhocPdpDelete(s_game_pdp, 0);
    s_game_pdp = -1;
  }
  if (s_pdp >= 0) {
    sceNetAdhocPdpDelete(s_pdp, 0);
    s_pdp = -1;
  }
}

static bool OpenPdp(void) {
  if (s_pdp >= 0)
    return true;
  s_pdp = sceNetAdhocPdpCreate(s_mac, kAdhocPort, 512, 0);
  if (s_pdp >= 0)
    s_game_pdp = sceNetAdhocPdpCreate(s_mac, kAdhocPort + 1, 8192, 0);
  return s_game_pdp >= 0;
}

static void SendPacket(const unsigned char *dest, uint8 type, bool ready) {
  if (s_pdp < 0)
    return;
  AdhocPacket pkt;
  memset(&pkt, 0, sizeof(pkt));
  pkt.magic = kPktMagic;
  pkt.protocol = kPktProtocol;
  pkt.type = type;
  pkt.extra = s_game_id;
  pkt.role = s_role == kSessionRole_Host ? 1 : 2;
  pkt.ready = ready ? 1 : 0;
  snprintf(pkt.name, sizeof(pkt.name), "%s", s_local.name);
  sceNetAdhocPdpSend(s_pdp, (unsigned char *)(dest != NULL ? dest : kBroadcastMac),
                     kAdhocPort, &pkt, sizeof(pkt), 0, 1);
}

static bool AdhocConnected(void) {
  int state = 0;
  if (sceNetAdhocctlGetState(&state) < 0)
    return false;
  return state == 1;
}

static void ResetSession(void) {
  ClosePdp();
  if (s_adhoc_joined || s_role != kSessionRole_None)
    sceNetAdhocctlDisconnect();
  s_adhoc_joined = false;
  s_role = kSessionRole_None;
  s_game_id = 0;
  s_game_started = false;
  s_advertising = false;
  s_guest_connected = false;
  s_start_sent = false;
  s_start_acked = false;
  s_join_pending = false;
  s_events = 0;
  s_error[0] = '\0';
  s_connect_state = kSessionConnect_Idle;
  memset(&s_remote, 0, sizeof(s_remote));
  memset(s_remote_mac, 0, sizeof(s_remote_mac));
  s_local.ready = false;
}

static void MakeGroupName(char *out) {
  // Group names are limited to 8 alphanumeric characters.
  snprintf(out, 9, "Z3%02X%02X%X", s_mac[2], s_mac[3], s_mac[4] & 0xf);
}

static bool PspHostStart(const char *name, char *err, size_t err_size) {
  ResetSession();
  if (!EnsureNetInit(err, err_size))
    return false;
  memset(&s_local, 0, sizeof(s_local));
  s_local.id = 1;
  if (name != NULL && name[0] != '\0')
    snprintf(s_local.name, sizeof(s_local.name), "%s", name);
  else
    snprintf(s_local.name, sizeof(s_local.name), "PSP-%02X%02X", s_mac[4], s_mac[5]);
  s_local.ready = true;
  MakeGroupName(s_group);
  int r = sceNetAdhocctlCreate(s_group);
  if (r < 0)
    return SetErr(err, err_size, "Could not advertise an Ad Hoc game. Check that WLAN is enabled.");
  s_role = kSessionRole_Host;
  s_advertising = true;
  s_phase_ms = NowMs();
  return true;
}

static void PspHostSendStart(void) {
  if (s_role != kSessionRole_Host || !s_guest_connected)
    return;
  s_game_id = sceKernelGetSystemTimeLow() | 1;
  s_last_start = NowMs();
  SendPacket(s_remote_mac, kPkt_Start, false);
  s_start_sent = true;
  s_start_ms = NowMs();
}

static void PspHostReopenSlot(void) {
  if (s_role != kSessionRole_Host)
    return;
  memset(&s_remote, 0, sizeof(s_remote));
  memset(s_remote_mac, 0, sizeof(s_remote_mac));
  s_guest_connected = false;
  s_start_sent = false;
  s_start_acked = false;
  s_advertising = true;
}
static void FailGuest(const char *msg) {
  snprintf(s_error, sizeof(s_error), "%s", msg);
  s_connect_state = kSessionConnect_Failed;
  s_events |= kSessionEvent_Failed;
}

static void HandlePacket(const unsigned char *src, const AdhocPacket *pkt) {
  if (s_role == kSessionRole_Host) {
    if (pkt->type == kPkt_Hello) {
      if (!s_guest_connected) {
        memcpy(s_remote_mac, src, 6);
        memcpy(s_remote.name, pkt->name, sizeof(s_remote.name));
        s_remote.name[sizeof(s_remote.name) - 1] = '\0';
        s_remote.ready = false;
        s_guest_connected = true;
        s_advertising = false;
        s_start_sent = false;
        s_start_acked = false;
        s_guest_join_ms = NowMs();
        s_events |= kSessionEvent_GuestJoined;
        SendPacket(s_remote_mac, kPkt_Welcome, false);
      } else if (memcmp(src, s_remote_mac, 6) != 0) {
        SendPacket(src, kPkt_Full, false);
      } else {
        SendPacket(src, kPkt_Welcome, false);
      }
    } else if (s_guest_connected && memcmp(src, s_remote_mac, 6) == 0) {
      if (pkt->type == kPkt_Ready) {
        s_remote.ready = pkt->ready != 0;
        s_events |= kSessionEvent_GuestReady;
      } else if (pkt->type == kPkt_StartAck && pkt->extra == s_game_id && s_start_sent && !s_start_acked) {
        s_start_acked = true;
        s_events |= kSessionEvent_StartAcked;
      } else if (pkt->type == kPkt_Leave) {
        memset(&s_remote, 0, sizeof(s_remote));
        memset(s_remote_mac, 0, sizeof(s_remote_mac));
        s_guest_connected = false;
        s_advertising = true;
        s_start_sent = false;
        s_start_acked = false;
        s_events |= kSessionEvent_GuestLeft;
      }
    }
  } else if (s_role == kSessionRole_Guest) {
    if (pkt->type == kPkt_Welcome && s_connect_state == kSessionConnect_Connecting) {
      memcpy(s_remote_mac, src, 6);
      memcpy(s_remote.name, pkt->name, sizeof(s_remote.name));
      s_remote.name[sizeof(s_remote.name) - 1] = '\0';
      s_remote.ready = false;
      s_connect_state = kSessionConnect_Connected;
    } else if (pkt->type == kPkt_Full && s_connect_state == kSessionConnect_Connecting) {
      FailGuest("That host already has a second player.");
    } else if (s_connect_state == kSessionConnect_Connected && !memcmp(src, s_remote_mac, 6)) {
      if (pkt->type == kPkt_Start) {
        if (!s_game_id)
          s_game_id = pkt->extra;
        if (s_game_id == pkt->extra)
          s_events |= kSessionEvent_HostStarted;
      } else if (pkt->type == kPkt_Leave) {
        FailGuest("The host left the lobby.");
      }
    }
  }
}

static void DrainPackets(void) {
  if (s_pdp < 0)
    return;
  for (int i = 0; i < 32; i++) {
    AdhocPacket pkt;
    unsigned char src[6];
    unsigned short port = 0;
    unsigned int len = sizeof(pkt);
    int r = sceNetAdhocPdpRecv(s_pdp, src, &port, &pkt, &len, 0, 1);
    if (r < 0)
      break;
    if (len >= sizeof(pkt) && pkt.magic == kPktMagic && pkt.protocol == kPktProtocol)
      HandlePacket(src, &pkt);
  }
}

static bool PeerListHasMac(const unsigned char *mac) {
  int len = 0;
  if (sceNetAdhocctlGetPeerList(&len, NULL) < 0 || len <= 0)
    return true;
  uint8 *buf = (uint8 *)malloc((size_t)len);
  if (buf == NULL)
    return true;
  int got = len;
  bool found = false;
  if (sceNetAdhocctlGetPeerList(&got, buf) >= 0) {
    const SceNetAdhocctlPeerInfo *p = (const SceNetAdhocctlPeerInfo *)buf;
    for (int guard = 0; guard < 16 && p != NULL; guard++) {
      if (memcmp(p->mac, mac, 6) == 0) {
        found = true;
        break;
      }
      p = p->next;
    }
  }
  free(buf);
  return found;
}

static void PollHost(void) {
  uint32 now = NowMs();
  if (!s_adhoc_joined) {
    if (AdhocConnected()) {
      s_adhoc_joined = true;
      s_phase_ms = now;
      if (!OpenPdp()) {
        snprintf(s_error, sizeof(s_error), "Could not open the Ad Hoc data socket.");
        s_events |= kSessionEvent_Failed;
      }
    } else if (now - s_phase_ms > 10000) {
      snprintf(s_error, sizeof(s_error), "Timed out starting the Ad Hoc session.");
      s_events |= kSessionEvent_Failed;
    }
    return;
  }
  if (!AdhocConnected()) {
    s_adhoc_joined = false;
    if (s_guest_connected) {
      memset(&s_remote, 0, sizeof(s_remote));
      memset(s_remote_mac, 0, sizeof(s_remote_mac));
      s_guest_connected = false;
      s_advertising = true;
      s_start_sent = false;
      s_start_acked = false;
      s_events |= kSessionEvent_GuestLeft;
    } else {
      snprintf(s_error, sizeof(s_error), "The Ad Hoc connection was lost.");
      s_events |= kSessionEvent_Failed;
    }
    return;
  }
  DrainPackets();
  if (s_guest_connected && now - s_guest_join_ms > 1500 && !PeerListHasMac(s_remote_mac)) {
    memset(&s_remote, 0, sizeof(s_remote));
    memset(s_remote_mac, 0, sizeof(s_remote_mac));
    s_guest_connected = false;
    s_advertising = true;
    s_start_sent = false;
    s_start_acked = false;
    s_events |= kSessionEvent_GuestLeft;
  }
  if (s_start_sent && !s_start_acked && now - s_last_start >= 200) {
    SendPacket(s_remote_mac, kPkt_Start, false);
    s_last_start = now;
  }
  if (s_start_sent && !s_start_acked && now - s_start_ms > 6000) {
    snprintf(s_error, sizeof(s_error), "The guest did not respond to the start request.");
    s_events |= kSessionEvent_Failed;
  }
}

static void PollGuest(void) {
  uint32 now = NowMs();
  if (s_connect_state == kSessionConnect_Connecting) {
    if (now - s_join_start_ms > 14000) {
      FailGuest("Timed out joining the host. Check that the host is still advertising.");
      return;
    }
    if (!s_adhoc_joined) {
      if (AdhocConnected()) {
        s_adhoc_joined = true;
        s_phase_ms = now;
        if (!OpenPdp()) {
          FailGuest("Could not open the Ad Hoc data socket.");
          return;
        }
        SendPacket(NULL, kPkt_Hello, false);
      } else if (now - s_phase_ms > 10000) {
        FailGuest("Timed out joining the host. Check that the host is still advertising.");
      }
      return;
    }
    if (!AdhocConnected()) {
      FailGuest("The connection to the host was lost.");
      return;
    }
    DrainPackets();
    if (s_connect_state == kSessionConnect_Connecting && now - s_phase_ms > 500) {
      s_phase_ms = now;
      SendPacket(NULL, kPkt_Hello, false);
    }
    return;
  }
  if (s_connect_state == kSessionConnect_Connected) {
    if (!AdhocConnected()) {
      FailGuest("The connection to the host was lost.");
      return;
    }
    if (now - s_last_ready >= 500) {
      SendPacket(s_remote_mac, kPkt_Ready, s_local.ready);
      s_last_ready = now;
    }
    DrainPackets();
  }
}
static bool PspScanStart(char *err, size_t err_size) {
  ResetSession();
  s_host_count = 0;
  if (!EnsureNetInit(err, err_size))
    return false;
  int r = sceNetAdhocctlScan();
  if (r < 0)
    return SetErr(err, err_size, "Could not scan for Ad Hoc games. Check that WLAN is enabled.");
  s_connect_state = kSessionConnect_Scanning;
  s_scan_ms = NowMs();
  return true;
}

static void PspScanStop(void) {
  if (s_connect_state == kSessionConnect_Scanning)
    s_connect_state = kSessionConnect_Idle;
}

static void ParseScanInfo(const uint8 *buf) {
  s_host_count = 0;
  const SceNetAdhocctlScanInfo *si = (const SceNetAdhocctlScanInfo *)buf;
  for (int guard = 0; guard < 16 && si != NULL; guard++) {
    char gname[9];
    memcpy(gname, si->name, 8);
    gname[8] = '\0';
    if (memcmp(gname, "Z3", kGroupPrefixLen) == 0 && s_host_count < kSessionMaxHosts) {
      int i = s_host_count++;
      memset(&s_hosts[i], 0, sizeof(s_hosts[i]));
      s_hosts[i].id = ((uint32)si->bssid[2] << 24) | ((uint32)si->bssid[3] << 16) |
                      ((uint32)si->bssid[4] << 8) | si->bssid[5];
      snprintf(s_hosts[i].name, sizeof(s_hosts[i].name), "Host %s", gname + kGroupPrefixLen);
      memcpy(s_host_mac[i], si->bssid, 6);
      s_host_info[i] = *si;
      s_host_info[i].next = NULL;
    }
    si = si->next;
  }
}

static void PollScan(void) {
  if (s_connect_state != kSessionConnect_Scanning)
    return;
  int state = 0;
  if (sceNetAdhocctlGetState(&state) >= 0 && state == 2)
    return;
  int len = 0;
  if (sceNetAdhocctlGetScanInfo(&len, NULL) >= 0 && len > 0) {
    uint8 *buf = (uint8 *)malloc((size_t)len);
    if (buf != NULL) {
      int got = len;
      if (sceNetAdhocctlGetScanInfo(&got, buf) >= 0)
        ParseScanInfo(buf);
      free(buf);
    }
    s_connect_state = kSessionConnect_Results;
    return;
  }
  if (NowMs() - s_scan_ms > 6000) {
    s_host_count = 0;
    s_connect_state = kSessionConnect_Results;
  }
}

static SessionConnectState PspConnectState(void) { return s_connect_state; }

static int PspGetHosts(SessionPeer *out, int max_hosts) {
  int n = s_host_count < max_hosts ? s_host_count : max_hosts;
  if (out != NULL)
    memcpy(out, s_hosts, sizeof(SessionPeer) * (size_t)n);
  return n;
}

static bool PspConnectToHost(uint32 id, char *err, size_t err_size) {
  int found = -1;
  for (int i = 0; i < s_host_count; i++) {
    if (s_hosts[i].id == id) {
      found = i;
      break;
    }
  }
  if (found < 0)
    return SetErr(err, err_size, "That game is no longer available.");
  SceNetAdhocctlScanInfo info = s_host_info[found];
  info.next = NULL;
  SessionPeer host = s_hosts[found];
  unsigned char host_mac[6];
  memcpy(host_mac, s_host_mac[found], 6);
  ResetSession();
  s_role = kSessionRole_Guest;
  s_remote = host;
  s_remote.ready = false;
  memcpy(s_remote_mac, host_mac, 6);
  memset(&s_local, 0, sizeof(s_local));
  s_local.id = 2;
  snprintf(s_local.name, sizeof(s_local.name), "PSP-%02X%02X", s_mac[4], s_mac[5]);
  s_local.ready = false;
  int r = sceNetAdhocctlJoin(&info);
  if (r < 0) {
    s_role = kSessionRole_None;
    return SetErr(err, err_size, "Could not join that Ad Hoc game.");
  }
  s_connect_state = kSessionConnect_Connecting;
  s_join_pending = true;
  s_join_start_ms = NowMs();
  s_phase_ms = s_join_start_ms;
  return true;
}

static void PspCancelConnect(void) { PspLeave(); }

static void PspLeave(void) {
  if (s_pdp >= 0) {
    if (s_role == kSessionRole_Host && s_guest_connected)
      SendPacket(s_remote_mac, kPkt_Leave, false);
    else if (s_role == kSessionRole_Guest && s_connect_state == kSessionConnect_Connected)
      SendPacket(s_remote_mac, kPkt_Leave, false);
  }
  ResetSession();
}

static bool PspGuestReady(void) {
  if (s_role == kSessionRole_Guest)
    return s_local.ready;
  return s_remote.ready;
}

static void PspSetGuestReady(bool ready) {
  if (s_role != kSessionRole_Guest || s_connect_state != kSessionConnect_Connected)
    return;
  s_local.ready = ready;
  SendPacket(s_remote_mac, kPkt_Ready, ready);
}

static void PspGuestAckStart(void) {
  if (s_role == kSessionRole_Guest && s_connect_state == kSessionConnect_Connected)
    SendPacket(s_remote_mac, kPkt_StartAck, false);
}

static const SessionPeer *PspLocalPeer(void) { return &s_local; }
static const SessionPeer *PspRemotePeer(void) { return &s_remote; }
static const char *PspError(void) { return s_error; }

static uint32 PspPoll(void) {
  if (s_role == kSessionRole_Host)
    PollHost();
  else if (s_role == kSessionRole_Guest)
    PollGuest();
  else
    PollScan();
  uint32 events = s_events;
  s_events = 0;
  return events;
}

uint32 Adhoc_GameId(void) { return s_game_id; }

void Adhoc_ConfirmGameStarted(void) {
  s_game_started = true;
  if (s_role == kSessionRole_Host)
    s_start_acked = true;
}

void Adhoc_SendGame(const void *data, int size) {
  sceNetAdhocPdpSend(s_game_pdp, s_remote_mac, kAdhocPort + 1, (void *)data, size, 0, 1);
}

static int Adhoc_ReceiveGameInternal(void *data, int capacity, unsigned int timeout_us) {
  // A lost lobby ACK must not strand the host in the start screen.
  if (s_role == kSessionRole_Guest && !s_game_started) {
    DrainPackets();
    if (s_events & kSessionEvent_HostStarted) {
      s_events &= ~kSessionEvent_HostStarted;
      PspGuestAckStart();
    }
  }
  if (s_game_pdp < 0)
    return 0;
  unsigned char mac[6];
  unsigned short port;
  unsigned int len = capacity;
  // A zero timeout alone would still leave the socket in blocking mode.
  int r = sceNetAdhocPdpRecv(s_game_pdp, mac, &port, data, &len, timeout_us, timeout_us == 0);
  return r >= 0 && port == kAdhocPort + 1 && !memcmp(mac, s_remote_mac, 6) ? (int)len : 0;
}

int Adhoc_ReceiveGame(void *data, int capacity) {
  return Adhoc_ReceiveGameInternal(data, capacity, 2000);
}

int Adhoc_ReceiveGameTimeout(void *data, int capacity, int timeout_us) {
  return Adhoc_ReceiveGameInternal(data, capacity, (unsigned int)timeout_us);
}

static const SessionProvider kPspProvider = {
  PspHostStart,
  PspLeave,
  PspHostSendStart,
  PspHostReopenSlot,
  PspPoll,
  PspGuestReady,
  PspSetGuestReady,
  PspGuestAckStart,
  PspScanStart,
  PspScanStop,
  PspConnectState,
  PspGetHosts,
  PspConnectToHost,
  PspCancelConnect,
  PspLeave,
  PspLocalPeer,
  PspRemotePeer,
  PspError,
  NULL,
};

const SessionProvider *Session_GetPlatformProvider(void) {
  return &kPspProvider;
}

#endif  // PSP


