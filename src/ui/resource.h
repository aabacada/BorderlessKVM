#pragma once

#define IDI_APP_ICON 101

// Tray menu IDs
#define IDM_TRAY_OPEN        2001
#define IDM_TRAY_TOGGLE      2002
#define IDM_TRAY_RECONNECT   2003
#define IDM_TRAY_OPEN_RECV   2004
#define IDM_TRAY_RUN_ADMIN   2005
#define IDM_TRAY_EXIT        2006

// Custom window messages
#define WM_BKVM_TRAY         (WM_APP + 1)
#define WM_BKVM_SHOW_WINDOW  (WM_APP + 2)
#define WM_BKVM_REFRESH_UI   (WM_APP + 3)
#define WM_BKVM_LOG_APPEND   (WM_APP + 4)
#define WM_BKVM_PROGRESS     (WM_APP + 5)
#define WM_BKVM_RECV_DONE    (WM_APP + 6)
#define WM_BKVM_EDGE_DRAG    (WM_APP + 7)
#define WM_BKVM_LAYOUT_CHANGED (WM_APP + 8)
#define WM_BKVM_CURSOR_BEGIN (WM_APP + 9)
#define WM_BKVM_CURSOR_END   (WM_APP + 10)
#define WM_BKVM_CLIP_APPLY   (WM_APP + 11)
