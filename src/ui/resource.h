#pragma once

#define IDI_APP_ICON 101

// Tray menu IDs
#define IDM_TRAY_OPEN        2001
#define IDM_TRAY_TOGGLE      2002
#define IDM_TRAY_RECONNECT   2003
#define IDM_TRAY_OPEN_RECV   2004
#define IDM_TRAY_RUN_ADMIN   2005
#define IDM_TRAY_LOCK_ALL    2007
#define IDM_TRAY_PASTE_REMOTE 2008
#define IDM_TRAY_EXIT        2006

// Custom window messages
#define WM_BKVM_TRAY            (WM_APP + 1)
#define WM_BKVM_SHOW_WINDOW     (WM_APP + 2)
#define WM_BKVM_REFRESH_UI      (WM_APP + 3)
#define WM_BKVM_LOG_APPEND      (WM_APP + 4)
#define WM_BKVM_PROGRESS        (WM_APP + 5)
#define WM_BKVM_RECV_DONE       (WM_APP + 6)
#define WM_BKVM_LAYOUT_CHANGED  (WM_APP + 8)
#define WM_BKVM_CURSOR_BEGIN    (WM_APP + 9)
#define WM_BKVM_CURSOR_END      (WM_APP + 10)
#define WM_BKVM_CLIP_APPLY      (WM_APP + 11)
#define WM_BKVM_IPC_SNAPSHOT    (WM_APP + 12)
#define WM_BKVM_IPC_DISCONNECT  (WM_APP + 13)
#define WM_BKVM_FILE_OFFER      (WM_APP + 14)
#define WM_BKVM_FOCUS_GLOW      (WM_APP + 15)
#define WM_BKVM_PROBE_RESULT    (WM_APP + 16)
#define WM_BKVM_ASYNC_STATUS    (WM_APP + 17)
#define WM_BKVM_LOCK_ALL        (WM_APP + 19)
#define WM_BKVM_PASTE_TRIGGER   (WM_APP + 20)
#define WM_BKVM_PULL_CANCELED   (WM_APP + 21)
#define WM_BKVM_GROUP_INVITE    (WM_APP + 22)
#define WM_BKVM_KICKED_FROM_GROUP (WM_APP + 23)
