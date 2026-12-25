#ifndef ZELDA3_SESSION_H_
#define ZELDA3_SESSION_H_

#include "types.h"

#define kSessionMaxName 32
#define kSessionMaxHosts 8

typedef enum SessionRole {
  kSessionRole_None = 0,
  kSessionRole_Host,
  kSessionRole_Guest,
} SessionRole;

typedef enum SessionConnectState {
  kSessionConnect_Idle = 0,
  kSessionConnect_Scanning,
  kSessionConnect_Results,
  kSessionConnect_Connecting,
  kSessionConnect_Connected,
  kSessionConnect_Failed,
} SessionConnectState;

typedef struct SessionPeer {
  uint32 id;
  char name[kSessionMaxName];
  bool ready;
} SessionPeer;

enum {
  kSessionEvent_GuestJoined = 1 << 0,
  kSessionEvent_GuestLeft = 1 << 1,
  kSessionEvent_GuestReady = 1 << 2,
  kSessionEvent_StartAcked = 1 << 3,
  kSessionEvent_HostStarted = 1 << 4,
  kSessionEvent_Failed = 1 << 5,
};

// Backend used by the launcher. All calls are non-blocking; Poll must be called
// regularly while a screen is active.
typedef struct SessionProvider {
  bool (*HostStart)(const char *name, char *err, size_t err_size);
  void (*HostStop)(void);
  void (*HostSendStart)(void);
  void (*HostReopenSlot)(void);

  uint32 (*Poll)(void);
  bool (*GuestReady)(void);
  void (*SetGuestReady)(bool ready);
  void (*GuestAckStart)(void);

  bool (*ScanStart)(char *err, size_t err_size);
  void (*ScanStop)(void);
  SessionConnectState (*ConnectState)(void);
  int (*GetHosts)(SessionPeer *out, int max_hosts);
  bool (*ConnectToHost)(uint32 id, char *err, size_t err_size);
  void (*CancelConnect)(void);
  void (*Leave)(void);

  const SessionPeer *(*LocalPeer)(void);
  const SessionPeer *(*RemotePeer)(void);
  const char *(*Error)(void);

  // Optional test hook (implemented by the Linux simulated provider).
  void (*SimulateToggleGuest)(void);
} SessionProvider;

const SessionProvider *Session_GetPlatformProvider(void);

#endif  // ZELDA3_SESSION_H_
