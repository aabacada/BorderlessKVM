#include "ui/main_window.h"
#include "core/config.h"
#include "core/logger.h"
#include "core/protocol.h"
#include "net/socket_util.h"
#include "ui/resource.h"
#include "ui/strings_zh_cn.h"
#include "win/dpi.h"
#include "win/drag_drop_detect.h"
#include "win/input_inject.h"
#include "win/system_win.h"
#include "win/utf8_util.h"

#include <algorithm>
#include <chrono>
#include <commctrl.h>
#include <shlobj.h>

namespace bkvm {
namespace ui {

namespace {

// Control IDs
enum CtrlId {
    ID_TAB = 100,
    ID_EDIT_KEY,
    ID_BTN_GEN_KEY,
    ID_BTN_COPY_KEY,
    ID_BTN_APPLY_KEY,
    ID_RADIO_ROW,
    ID_RADIO_GRID,
    ID_BTN_RESCAN,

    ID_CHK_ENABLE_SHARING,
    ID_CHK_AVOID_CORNERS,
    ID_CHK_CLIP_TEXT,
    ID_CHK_CLIP_IMAGE,
    ID_CHK_CLIP_FILES,
    ID_CHK_EDGE_DRAG,
    ID_BTN_BROWSE_RECV,
    ID_BTN_OPEN_RECV,
    ID_CHK_AUTOSTART,
    ID_BTN_RUN_ADMIN,

    ID_BTN_SAVE_NET,
    ID_BTN_FIREWALL,
    ID_BTN_ADD_MANUAL,
    ID_BTN_DEL_MANUAL,

    ID_BTN_CLEAR_LOG,
    ID_BTN_COPY_LOG,
};

constexpr UINT_PTR kTimerRefresh = 10;

std::string JoinIps(const std::vector<std::string>& ips) {
    if (ips.empty()) return "127.0.0.1";
    std::string out;
    for (size_t i = 0; i < ips.size(); ++i) {
        if (i > 0) out += ", ";
        out += ips[i];
    }
    return out;
}

} // namespace

MainWindow::~MainWindow() {
    shutting_down_ = true;
    hook_.Stop();
    clipboard_.Stop();
    file_sender_.CancelAll();
    StopNetworkServices();
    {
        std::lock_guard<std::mutex> lock(send_threads_mutex_);
        for (auto& t : send_threads_) {
            if (t.joinable()) t.join();
        }
        send_threads_.clear();
    }
    Logger::Instance().SetListener(nullptr);
    progress_popup_.Destroy();
    tray_.Destroy();
    if (font_) {
        DeleteObject(font_);
        font_ = nullptr;
    }
}

void MainWindow::CreateFontScaled() {
    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    LOGFONTW lf{};
    lf.lfHeight = -win::ScaleByDpi(12, dpi);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Microsoft YaHei");
    font_ = CreateFontIndirectW(&lf);
    if (!font_) {
        font_ = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }
}

bool MainWindow::Initialize(HINSTANCE hinst, bool start_minimized) {
    hinst_ = hinst;
    app_icon_ = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));

    // Load config
    config_path_utf8_ = win::GetAppDataConfigPathUtf8();
    LoadConfig(config_path_utf8_, cfg_);
    EnsureConfigDefaults(cfg_, win::GetLocalComputerNameUtf8());
    if (cfg_.receive_dir.empty()) {
        cfg_.receive_dir = win::GetDefaultReceiveDirUtf8();
    }
    cfg_.auto_start = win::IsAutoStartEnabled();
    SaveConfig(config_path_utf8_, cfg_);

    master_key_ = crypto::DeriveMasterKey(cfg_.security_key);
    layout_.SetMode(cfg_.layout_mode);
    layout_.SetOrder(cfg_.layout_order);
    layout_.EnsureMachine(cfg_.machine_id);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hIcon = app_icon_;
    wc.hIconSm = app_icon_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = WindowClassName();
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0, WindowClassName(), win::Utf8ToWide(str::kAppTitle).c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 720, 560,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    int win_w = win::ScaleByDpi(720, dpi);
    int win_h = win::ScaleByDpi(560, dpi);
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int win_x = wa.left + (wa.right - wa.left - win_w) / 2;
    int win_y = wa.top + (wa.bottom - wa.top - win_h) / 2;
    SetWindowPos(hwnd_, nullptr, win_x, win_y, win_w, win_h, SWP_NOZORDER);

    CreateFontScaled();
    CreateControls();
    ShowTab(0);

    // Log listener
    Logger::Instance().SetListener([this](const std::string& line) {
        if (shutting_down_.load() || !hwnd_) return;
        auto* copy = new std::string(line);
        if (!PostMessageW(hwnd_, WM_BKVM_LOG_APPEND, 0, reinterpret_cast<LPARAM>(copy))) {
            delete copy;
        }
    });

    // Tray & progress popup
    tray_.Create(hwnd_, app_icon_, WM_BKVM_TRAY, str::kAppName);
    progress_popup_.Create(hinst_, font_);
    progress_popup_.SetCancelCallback([this](uint64_t tid, bool is_sending) {
        if (is_sending) {
            file_sender_.Cancel(tid);
        } else {
            file_receiver_.CancelActive(tid);
            ByteWriter w;
            w.WriteU64(tid);
            mesh_.BroadcastControl(MsgType::FileTransferCancel, w.Data().data(), w.Data().size());
        }
    });

    // File receiver callbacks
    file_receiver_.SetCallbacks(
        [this](const FileTransferProgress& p) { OnTransferProgressAsync(p); },
        [this](const FileTransferProgress& p) { OnTransferReceiveCompleteAsync(p); });

    // Start network services
    StartNetworkServices();

    // Start clipboard monitor
    win::ClipboardCallbacks ccb;
    ccb.on_text = [this](const std::string& t) { OnLocalClipboardText(t); };
    ccb.on_image_dib = [this](const std::vector<uint8_t>& d) { OnLocalClipboardImage(d); };
    ccb.on_files = [this](const std::vector<std::string>& p) { OnLocalClipboardFiles(p); };
    clipboard_.Start(hinst_, ccb);

    // Start low-level input hooks
    win::HookCallbacks hcb;
    hcb.is_sharing_enabled = [this]() { return cfg_.enable_sharing; };
    hcb.is_avoid_corners = [this]() { return cfg_.avoid_corners; };
    hcb.get_corner_deadzone = [this]() { return cfg_.corner_deadzone_px; };
    hcb.is_controlling_remote = [this]() { return engine_.GetFocusMode() == FocusMode::ControllingRemote; };
    hcb.is_controlled_by_remote = [this]() { return engine_.GetFocusMode() == FocusMode::ControlledByRemote; };
    hcb.on_local_edge_cross = [this](Edge edge, double norm_pos, bool dragging) {
        return HandleLocalEdgeCross(edge, norm_pos, dragging);
    };
    hcb.on_controlled_edge_exit = [this](Edge exit_edge, double norm_pos) {
        HandleControlledEdgeExit(exit_edge, norm_pos);
    };
    hcb.on_remote_mouse_rel = [this](int32_t dx, int32_t dy) {
        uint64_t tid = engine_.GetTargetId();
        if (tid == 0) return;
        ByteWriter w;
        w.WriteI32(dx);
        w.WriteI32(dy);
        mesh_.SendControl(tid, MsgType::MouseMoveRel, w.Data());
    };
    hcb.on_remote_mouse_button = [this](MouseButtonKind btn, bool down) {
        uint64_t tid = engine_.GetTargetId();
        if (tid == 0) return;
        ByteWriter w;
        w.WriteU8(static_cast<uint8_t>(btn));
        w.WriteU8(down ? 1 : 0);
        mesh_.SendControl(tid, MsgType::MouseButton, w.Data());
    };
    hcb.on_remote_mouse_wheel = [this](int32_t delta, bool horizontal) {
        uint64_t tid = engine_.GetTargetId();
        if (tid == 0) return;
        ByteWriter w;
        w.WriteI32(delta);
        w.WriteU8(horizontal ? 1 : 0);
        mesh_.SendControl(tid, MsgType::MouseWheel, w.Data());
    };
    hcb.on_remote_key = [this](uint16_t vk, uint16_t scan, bool is_up, bool is_ext) {
        uint64_t tid = engine_.GetTargetId();
        if (tid == 0) return;
        if (is_up) engine_.TrackLocalKeyReleased(vk);
        else engine_.TrackLocalKeyPressed(vk);
        ByteWriter w;
        w.WriteU16(vk);
        w.WriteU16(scan);
        w.WriteU8(is_up ? 1 : 0);
        w.WriteU8(is_ext ? 1 : 0);
        mesh_.SendControl(tid, MsgType::KeyEvent, w.Data());
    };
    hcb.on_emergency_escape = [this]() { HandleEmergencyEscape(); };

    if (!hook_.Start(hinst_, hcb)) {
        Logger::Instance().Warn("安装全局键鼠钩子失败，请尝试以管理员身份重新启动。");
    } else {
        Logger::Instance().Info("无界键鼠已启动，正在等待局域网设备连接...");
    }

    RefreshDevicesUI();
    UpdateTrayTooltip();
    SetTimer(hwnd_, kTimerRefresh, 1500, nullptr);

    if (!start_minimized) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
    } else {
        ShowWindow(hwnd_, SW_HIDE);
    }
    return true;
}

void MainWindow::CreateControls() {
    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    auto sc = [&](int v) { return win::ScaleByDpi(v, dpi); };

    RECT crc{};
    GetClientRect(hwnd_, &crc);
    int cw = crc.right;
    int ch = crc.bottom;

    tab_ctrl_ = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                sc(10), sc(10), cw - sc(20), ch - sc(20),
                                hwnd_, reinterpret_cast<HMENU>(ID_TAB), hinst_, nullptr);
    SendMessageW(tab_ctrl_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    const char* tabs[] = {str::kTabDevices, str::kTabSharing, str::kTabNetwork, str::kTabStatus};
    for (int i = 0; i < 4; ++i) {
        std::wstring tw = win::Utf8ToWide(tabs[i]);
        TCITEMW tie{};
        tie.mask = TCIF_TEXT;
        tie.pszText = const_cast<wchar_t*>(tw.c_str());
        TabCtrl_InsertItem(tab_ctrl_, i, &tie);
    }

    auto make_ctrl = [&](const wchar_t* cls, const std::string& text, DWORD style,
                         int x, int y, int w, int h, int id, std::vector<HWND>& group) -> HWND {
        HWND c = CreateWindowExW(0, cls, win::Utf8ToWide(text).c_str(),
                                 WS_CHILD | style, x, y, w, h, hwnd_,
                                 id ? reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)) : nullptr,
                                 hinst_, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
        group.push_back(c);
        return c;
    };

    const int ox = sc(24);
    const int oy = sc(48);
    const int content_w = cw - sc(48);

    // ---- Tab 0: Devices & Layout ----
    lbl_local_info_ = make_ctrl(L"STATIC", "", SS_LEFT, ox, oy, content_w, sc(22), 0, tab0_ctrls_);

    make_ctrl(L"STATIC", str::kSecurityKeyLabel, SS_LEFT, ox, oy + sc(30), sc(260), sc(20), 0, tab0_ctrls_);
    edit_sec_key_ = make_ctrl(L"EDIT", cfg_.security_key, WS_BORDER | ES_AUTOHSCROLL,
                              ox, oy + sc(52), sc(240), sc(26), ID_EDIT_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnGenKey, BS_PUSHBUTTON, ox + sc(250), oy + sc(51), sc(90), sc(28), ID_BTN_GEN_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnCopyKey, BS_PUSHBUTTON, ox + sc(348), oy + sc(51), sc(70), sc(28), ID_BTN_COPY_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnApplyKey, BS_PUSHBUTTON, ox + sc(426), oy + sc(51), sc(100), sc(28), ID_BTN_APPLY_KEY, tab0_ctrls_);

    make_ctrl(L"STATIC", str::kLayoutLabel, SS_LEFT, ox, oy + sc(90), sc(360), sc(20), 0, tab0_ctrls_);
    radio_row_ = make_ctrl(L"BUTTON", str::kRadioRow1x4, BS_AUTORADIOBUTTON | WS_GROUP,
                           ox + sc(350), oy + sc(88), sc(160), sc(22), ID_RADIO_ROW, tab0_ctrls_);
    radio_grid_ = make_ctrl(L"BUTTON", str::kRadioGrid2x2, BS_AUTORADIOBUTTON,
                            ox + sc(518), oy + sc(88), sc(130), sc(22), ID_RADIO_GRID, tab0_ctrls_);
    SendMessageW(cfg_.layout_mode == LayoutMode::Grid2x2 ? radio_grid_ : radio_row_, BM_SETCHECK, BST_CHECKED, 0);

    layout_canvas_.Create(hwnd_, hinst_, ox, oy + sc(116), content_w, sc(168), font_);
    layout_canvas_.SetReorderCallback([this](size_t from, size_t to) {
        layout_.ReorderSlot(from, to);
        cfg_.layout_order = layout_.Order();
        SaveConfig(config_path_utf8_, cfg_);
        Logger::Instance().Info("已更新屏幕排列顺序。");
        RefreshDevicesUI();
    });
    tab0_ctrls_.push_back(layout_canvas_.Handle());

    make_ctrl(L"STATIC", str::kDiscoveredLabel, SS_LEFT, ox, oy + sc(296), sc(260), sc(20), 0, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnRescan, BS_PUSHBUTTON, ox + content_w - sc(130), oy + sc(292), sc(130), sc(26), ID_BTN_RESCAN, tab0_ctrls_);
    list_devices_ = make_ctrl(L"LISTBOX", "", WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                              ox, oy + sc(322), content_w, sc(126), 0, tab0_ctrls_);

    // ---- Tab 1: Sharing settings ----
    int sy = oy + sc(6);
    chk_enable_sharing_ = make_ctrl(L"BUTTON", str::kChkEnableSharing, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_ENABLE_SHARING, tab1_ctrls_); sy += sc(32);
    chk_avoid_corners_ = make_ctrl(L"BUTTON", str::kChkAvoidCorners, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_AVOID_CORNERS, tab1_ctrls_); sy += sc(32);
    chk_clip_text_ = make_ctrl(L"BUTTON", str::kChkClipText, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_CLIP_TEXT, tab1_ctrls_); sy += sc(32);
    chk_clip_image_ = make_ctrl(L"BUTTON", str::kChkClipImage, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_CLIP_IMAGE, tab1_ctrls_); sy += sc(32);
    chk_clip_files_ = make_ctrl(L"BUTTON", str::kChkClipFiles, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_CLIP_FILES, tab1_ctrls_); sy += sc(32);
    chk_edge_drag_ = make_ctrl(L"BUTTON", str::kChkEdgeDrag, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_EDGE_DRAG, tab1_ctrls_); sy += sc(40);

    make_ctrl(L"STATIC", str::kRecvDirLabel, SS_LEFT, ox, sy, sc(150), sc(20), 0, tab1_ctrls_); sy += sc(22);
    edit_recv_dir_ = make_ctrl(L"EDIT", cfg_.receive_dir, WS_BORDER | ES_AUTOHSCROLL | ES_READONLY,
                               ox, sy, content_w - sc(188), sc(26), 0, tab1_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnBrowse, BS_PUSHBUTTON, ox + content_w - sc(180), sy - 1, sc(84), sc(28), ID_BTN_BROWSE_RECV, tab1_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnOpenDir, BS_PUSHBUTTON, ox + content_w - sc(88), sy - 1, sc(88), sc(28), ID_BTN_OPEN_RECV, tab1_ctrls_);
    sy += sc(44);

    chk_autostart_ = make_ctrl(L"BUTTON", str::kChkAutoStart, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_AUTOSTART, tab1_ctrls_); sy += sc(44);

    bool is_admin = win::IsRunningAsAdmin();
    lbl_admin_state_ = make_ctrl(L"STATIC", is_admin ? str::kAdminYes : str::kAdminNo, SS_LEFT, ox, sy, content_w, sc(22), 0, tab1_ctrls_); sy += sc(28);
    btn_run_admin_ = make_ctrl(L"BUTTON", str::kBtnRunAdmin, BS_PUSHBUTTON, ox, sy, sc(190), sc(30), ID_BTN_RUN_ADMIN, tab1_ctrls_);
    if (is_admin) EnableWindow(btn_run_admin_, FALSE);

    SendMessageW(chk_enable_sharing_, BM_SETCHECK, cfg_.enable_sharing ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_avoid_corners_, BM_SETCHECK, cfg_.avoid_corners ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_clip_text_, BM_SETCHECK, cfg_.share_clipboard_text ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_clip_image_, BM_SETCHECK, cfg_.share_clipboard_image ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_clip_files_, BM_SETCHECK, cfg_.share_files ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_edge_drag_, BM_SETCHECK, cfg_.enable_edge_drag_drop ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_autostart_, BM_SETCHECK, cfg_.auto_start ? BST_CHECKED : BST_UNCHECKED, 0);

    // ---- Tab 2: Network & manual peers ----
    int ny = oy + sc(10);
    make_ctrl(L"STATIC", str::kUdpPortLabel, SS_LEFT, ox, ny + sc(3), sc(120), sc(20), 0, tab2_ctrls_);
    edit_udp_port_ = make_ctrl(L"EDIT", std::to_string(cfg_.udp_port), WS_BORDER | ES_NUMBER, ox + sc(126), ny, sc(100), sc(26), 0, tab2_ctrls_);
    make_ctrl(L"STATIC", str::kTcpPortLabel, SS_LEFT, ox + sc(260), ny + sc(3), sc(120), sc(20), 0, tab2_ctrls_);
    edit_tcp_port_ = make_ctrl(L"EDIT", std::to_string(cfg_.tcp_port), WS_BORDER | ES_NUMBER, ox + sc(386), ny, sc(100), sc(26), 0, tab2_ctrls_);
    ny += sc(44);

    make_ctrl(L"BUTTON", str::kBtnSaveRestartNet, BS_PUSHBUTTON, ox, ny, sc(150), sc(30), ID_BTN_SAVE_NET, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnFirewall, BS_PUSHBUTTON, ox + sc(166), ny, sc(230), sc(30), ID_BTN_FIREWALL, tab2_ctrls_);
    ny += sc(54);

    make_ctrl(L"STATIC", str::kManualPeersLabel, SS_LEFT, ox, ny, content_w, sc(22), 0, tab2_ctrls_); ny += sc(26);
    edit_manual_ip_ = make_ctrl(L"EDIT", "", WS_BORDER | ES_AUTOHSCROLL, ox, ny, content_w - sc(200), sc(26), 0, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnAdd, BS_PUSHBUTTON, ox + content_w - sc(190), ny - 1, sc(84), sc(28), ID_BTN_ADD_MANUAL, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnRemove, BS_PUSHBUTTON, ox + content_w - sc(98), ny - 1, sc(98), sc(28), ID_BTN_DEL_MANUAL, tab2_ctrls_);
    ny += sc(38);

    list_manual_ = make_ctrl(L"LISTBOX", "", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, ox, ny, content_w, sc(240), 0, tab2_ctrls_);
    for (const auto& mp : cfg_.manual_peers) {
        SendMessageW(list_manual_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(mp).c_str()));
    }

    // ---- Tab 3: Status & logs ----
    lbl_status_summary_ = make_ctrl(L"STATIC", str::kStatusHint, SS_LEFT, ox, oy + sc(4), content_w, sc(24), 0, tab3_ctrls_);
    edit_log_ = make_ctrl(L"EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                          ox, oy + sc(32), content_w, sc(376), 0, tab3_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnClearLog, BS_PUSHBUTTON, ox, oy + sc(418), sc(100), sc(28), ID_BTN_CLEAR_LOG, tab3_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnCopyLog, BS_PUSHBUTTON, ox + sc(112), oy + sc(418), sc(100), sc(28), ID_BTN_COPY_LOG, tab3_ctrls_);
}

void MainWindow::ShowTab(int index) {
    current_tab_ = index;
    auto set_vis = [](const std::vector<HWND>& ctrls, bool vis) {
        for (HWND h : ctrls) ShowWindow(h, vis ? SW_SHOW : SW_HIDE);
    };
    set_vis(tab0_ctrls_, index == 0);
    set_vis(tab1_ctrls_, index == 1);
    set_vis(tab2_ctrls_, index == 2);
    set_vis(tab3_ctrls_, index == 3);
    if (index == 3) RefreshLogFull();
}

void MainWindow::StartNetworkServices() {
    ScreenRect vs = win::GetVirtualScreenRect();

    net::MeshCallbacks mcb;
    mcb.on_peer_connected = [this](const MachineInfo& peer) {
        Logger::Instance().Info("已连接设备：" + peer.name + " (" + peer.ip + ")");
        layout_.EnsureMachine(peer.id);
        cfg_.layout_order = layout_.Order();
        SaveConfig(config_path_utf8_, cfg_);
        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
    };
    mcb.on_peer_disconnected = [this](uint64_t peer_id) {
        Logger::Instance().Warn("设备已断开连接。");
        file_receiver_.CleanupPeer(peer_id);
        if (engine_.HandlePeerDisconnected(peer_id)) {
            win::ReleaseAllModifierKeys();
            if (hwnd_) PostMessageW(hwnd_, WM_BKVM_CURSOR_END, 0, 0);
        }
        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
    };
    mcb.on_auth_failed = [this](const std::string& ip, uint16_t) {
        Logger::Instance().Warn("来自 " + ip + " 的连接安全码校验失败，已拒绝。");
    };
    mcb.on_message = [this](uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len) {
        HandleNetworkMessage(peer_id, ch, type, body, len);
    };

    uint16_t bound = 0;
    if (!mesh_.Start(cfg_.machine_id, cfg_.machine_name, cfg_.tcp_port, vs, master_key_, cfg_.manual_peers, mcb, &bound)) {
        Logger::Instance().Error("无法监听 TCP 端口 " + std::to_string(cfg_.tcp_port) + "，请检查端口占用。");
    } else {
        Logger::Instance().Info("TCP 服务已启动，端口：" + std::to_string(bound));
    }

    bool disc_ok = discovery_.Start(
        cfg_.machine_id, cfg_.machine_name, cfg_.udp_port, cfg_.tcp_port, vs, master_key_,
        [this](const net::DiscoveredPeer& dp) {
            if (dp.auth_ok && !mesh_.IsPeerConnected(dp.machine_id)) {
                mesh_.ConnectToPeer(dp.ip, dp.tcp_port, dp.machine_id);
            }
        });
    if (!disc_ok) {
        Logger::Instance().Warn("无法绑定 UDP 发现端口 " + std::to_string(cfg_.udp_port) + "，仍可使用手动 IP 连接。");
    }
}

void MainWindow::StopNetworkServices() {
    discovery_.Stop();
    mesh_.Stop();
}

void MainWindow::ReconnectAll() {
    Logger::Instance().Info("正在重新扫描并连接局域网设备...");
    discovery_.SendBroadcastNow();
    for (const auto& dp : discovery_.GetDiscoveredPeers()) {
        if (dp.auth_ok && !mesh_.IsPeerConnected(dp.machine_id)) {
            mesh_.ConnectToPeer(dp.ip, dp.tcp_port, dp.machine_id);
        }
    }
}

void MainWindow::ApplySecurityKey(const std::string& new_key) {
    if (new_key.size() < 4) {
        MessageBoxW(hwnd_, L"\u5B89\u5168\u7801\u957F\u5EA6\u81F3\u5C11\u4E3A 4 \u4E2A\u5B57\u7B26\u3002",
                    win::Utf8ToWide(str::kAppName).c_str(), MB_ICONWARNING | MB_OK);
        return;
    }
    cfg_.security_key = new_key;
    master_key_ = crypto::DeriveMasterKey(cfg_.security_key);
    SaveConfig(config_path_utf8_, cfg_);
    StopNetworkServices();
    StartNetworkServices();
    Logger::Instance().Info("已应用新安全码并重启网络服务。");
    RefreshDevicesUI();
}

void MainWindow::HandleNetworkMessage(uint64_t peer_id, ChannelType, MsgType type, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    switch (type) {
        case MsgType::MouseMoveRel: {
            int32_t dx = 0, dy = 0;
            if (r.ReadI32(dx) && r.ReadI32(dy)) {
                win::InjectMouseMoveRel(dx, dy);
            }
            break;
        }
        case MsgType::MouseMoveAbs: {
            double nx = 0.0, ny = 0.0;
            if (r.ReadF64(nx) && r.ReadF64(ny)) {
                ScreenRect vs = win::GetVirtualScreenRect();
                int32_t x = vs.left + static_cast<int32_t>(nx * double(std::max(1, vs.width - 1)));
                int32_t y = vs.top + static_cast<int32_t>(ny * double(std::max(1, vs.height - 1)));
                win::InjectMouseMoveAbs(x, y);
            }
            break;
        }
        case MsgType::MouseButton: {
            uint8_t btn = 0, down = 0;
            if (r.ReadU8(btn) && r.ReadU8(down)) {
                win::InjectMouseButton(static_cast<MouseButtonKind>(btn), down != 0);
            }
            break;
        }
        case MsgType::MouseWheel: {
            int32_t delta = 0;
            uint8_t horiz = 0;
            if (r.ReadI32(delta) && r.ReadU8(horiz)) {
                win::InjectMouseWheel(delta, horiz != 0);
            }
            break;
        }
        case MsgType::KeyEvent: {
            uint16_t vk = 0, scan = 0;
            uint8_t is_up = 0, is_ext = 0;
            if (r.ReadU16(vk) && r.ReadU16(scan) && r.ReadU8(is_up) && r.ReadU8(is_ext)) {
                win::InjectKeyEvent(vk, scan, is_up != 0, is_ext != 0);
            }
            break;
        }
        case MsgType::ReleaseAllKeys: {
            win::ReleaseAllModifierKeys();
            break;
        }
        case MsgType::FocusEnter: {
            uint8_t edge_u8 = 0;
            double norm_pos = 0.5;
            if (r.ReadU8(edge_u8) && r.ReadF64(norm_pos)) {
                engine_.EnterControlledByRemote(peer_id);
                ScreenRect vs = win::GetVirtualScreenRect();
                Point2D pos = MapEntryPosition(vs, static_cast<Edge>(edge_u8), norm_pos);
                win::InjectMouseMoveAbs(pos.x, pos.y);
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
            }
            break;
        }
        case MsgType::FocusLeave: {
            win::ReleaseAllModifierKeys();
            if (engine_.GetFocusMode() == FocusMode::ControlledByRemote && engine_.GetControllerId() == peer_id) {
                engine_.ReturnToLocal();
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
            }
            break;
        }
        case MsgType::FocusSwitch: {
            uint8_t exit_edge_u8 = 0;
            double norm_pos = 0.5;
            if (r.ReadU8(exit_edge_u8) && r.ReadF64(norm_pos)) {
                Edge exit_edge = static_cast<Edge>(exit_edge_u8);
                auto online = mesh_.GetOnlinePeers();
                MachineInfo self_info;
                self_info.id = cfg_.machine_id;
                self_info.online = true;
                online.push_back(self_info);

                auto next_id = layout_.FindNeighbor(peer_id, exit_edge, online);
                if (next_id && *next_id == cfg_.machine_id) {
                    // Return control to local PC
                    ScreenRect vs = win::GetVirtualScreenRect();
                    Point2D restore = MapEntryPosition(vs, OppositeEdge(exit_edge), norm_pos);
                    LeaveRemoteControlAndRestore(restore, true);
                } else if (next_id && *next_id != peer_id) {
                    // Hop directly from peer_id to next_id
                    mesh_.SendControl(peer_id, MsgType::ReleaseAllKeys, nullptr, 0);
                    mesh_.SendControl(peer_id, MsgType::FocusLeave, nullptr, 0);
                    engine_.EnterControllingRemote(*next_id);
                    ByteWriter w;
                    w.WriteU8(static_cast<uint8_t>(OppositeEdge(exit_edge)));
                    w.WriteF64(norm_pos);
                    mesh_.SendControl(*next_id, MsgType::FocusEnter, w.Data());
                    if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
                }
            }
            break;
        }
        case MsgType::ClipText: {
            if (!cfg_.share_clipboard_text) break;
            std::string text;
            if (r.ReadString(text, 8 * 1024 * 1024)) {
                engine_.ClipGuard().RecordRemoteReceived(crypto::Sha256(text));
                PendingClip pc;
                pc.kind = PendingClip::Text;
                pc.text = std::move(text);
                {
                    std::lock_guard<std::mutex> lock(pending_clip_mutex_);
                    pending_clips_.push_back(std::move(pc));
                }
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_CLIP_APPLY, 0, 0);
            }
            break;
        }
        case MsgType::ClipImage: {
            if (!cfg_.share_clipboard_image) break;
            uint32_t sz = 0;
            if (r.ReadU32(sz) && sz > 0 && sz <= r.Remaining()) {
                std::vector<uint8_t> dib(body + (len - r.Remaining()), body + (len - r.Remaining()) + sz);
                engine_.ClipGuard().RecordRemoteReceived(crypto::Sha256(dib));
                PendingClip pc;
                pc.kind = PendingClip::ImageDib;
                pc.dib = std::move(dib);
                {
                    std::lock_guard<std::mutex> lock(pending_clip_mutex_);
                    pending_clips_.push_back(std::move(pc));
                }
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_CLIP_APPLY, 0, 0);
            }
            break;
        }
        case MsgType::FileTransferStart:
            file_receiver_.HandleStart(peer_id, body, len, cfg_.receive_dir);
            break;
        case MsgType::FileEntryHeader:
            file_receiver_.HandleEntryHeader(peer_id, body, len);
            break;
        case MsgType::FileDataChunk:
            file_receiver_.HandleDataChunk(peer_id, body, len);
            break;
        case MsgType::FileEntryEnd:
            file_receiver_.HandleEntryEnd(peer_id, body, len);
            break;
        case MsgType::FileTransferComplete:
            file_receiver_.HandleComplete(peer_id, body, len);
            break;
        case MsgType::FileTransferCancel:
            file_receiver_.HandleCancel(peer_id, body, len);
            break;
        default:
            break;
    }
}

bool MainWindow::HandleLocalEdgeCross(Edge edge, double norm_pos, bool is_left_dragging) {
    auto online = mesh_.GetOnlinePeers();
    if (online.empty()) return false;

    MachineInfo self_info;
    self_info.id = cfg_.machine_id;
    self_info.online = true;
    online.push_back(self_info);

    auto target = layout_.FindNeighbor(cfg_.machine_id, edge, online);
    if (!target) return false;

    if (is_left_dragging && cfg_.share_files && cfg_.enable_edge_drag_drop) {
        int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t prev_ms = last_edge_drag_ms_.load();
        if (now_ms - prev_ms >= 1500 && last_edge_drag_ms_.compare_exchange_strong(prev_ms, now_ms)) {
            if (hwnd_) {
                auto* tid = new uint64_t(*target);
                if (!PostMessageW(hwnd_, WM_BKVM_EDGE_DRAG, 0, reinterpret_cast<LPARAM>(tid))) {
                    delete tid;
                }
            }
        }
        return false; // Let drag finish/cancel gracefully on UI thread
    }

    last_exit_edge_ = edge;
    last_exit_norm_ = norm_pos;
    engine_.EnterControllingRemote(*target);

    ByteWriter w;
    w.WriteU8(static_cast<uint8_t>(OppositeEdge(edge)));
    w.WriteF64(norm_pos);
    mesh_.SendControl(*target, MsgType::FocusEnter, w.Data());

    if (hwnd_) {
        PostMessageW(hwnd_, WM_BKVM_CURSOR_BEGIN, 0, 0);
        PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
    }
    return true;
}

void MainWindow::HandleControlledEdgeExit(Edge exit_edge, double norm_pos) {
    uint64_t controller_id = engine_.GetControllerId();
    if (controller_id == 0) return;
    ByteWriter w;
    w.WriteU8(static_cast<uint8_t>(exit_edge));
    w.WriteF64(norm_pos);
    mesh_.SendControl(controller_id, MsgType::FocusSwitch, w.Data());
}

void MainWindow::LeaveRemoteControlAndRestore(const Point2D& restore_pos, bool notify_peer) {
    uint64_t tid = engine_.GetTargetId();
    if (notify_peer && tid != 0) {
        mesh_.SendControl(tid, MsgType::ReleaseAllKeys, nullptr, 0);
        mesh_.SendControl(tid, MsgType::FocusLeave, nullptr, 0);
    }
    engine_.ReturnToLocal();
    win::ReleaseAllModifierKeys();
    auto* pt = new Point2D(restore_pos);
    if (!hwnd_ || !PostMessageW(hwnd_, WM_BKVM_CURSOR_END, 0, reinterpret_cast<LPARAM>(pt))) {
        delete pt;
    }
    if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
}

void MainWindow::HandleEmergencyEscape() {
    ScreenRect vs = win::GetVirtualScreenRect();
    Point2D center{vs.left + vs.width / 2, vs.top + vs.height / 2};
    LeaveRemoteControlAndRestore(center, true);
    Logger::Instance().Info("已通过快捷键 Ctrl+Alt+Home 强制收回本机控制权。");
}

void MainWindow::OnLocalClipboardText(const std::string& text_utf8) {
    if (!cfg_.share_clipboard_text) return;
    if (engine_.ClipGuard().ShouldIgnore(crypto::Sha256(text_utf8))) return;
    ByteWriter w;
    w.WriteString(text_utf8);
    mesh_.BroadcastControl(MsgType::ClipText, w.Data().data(), w.Data().size());
}

void MainWindow::OnLocalClipboardImage(const std::vector<uint8_t>& dib) {
    if (!cfg_.share_clipboard_image) return;
    if (engine_.ClipGuard().ShouldIgnore(crypto::Sha256(dib))) return;
    auto online = mesh_.GetOnlinePeers();
    for (const auto& p : online) {
        std::thread([this, pid = p.id, dib]() {
            ByteWriter w;
            w.WriteU32(static_cast<uint32_t>(dib.size()));
            w.WriteBytes(dib.data(), dib.size());
            mesh_.SendData(pid, MsgType::ClipImage, w.Data());
        }).detach();
    }
}

void MainWindow::OnLocalClipboardFiles(const std::vector<std::string>& paths_utf8) {
    if (!cfg_.share_files) return;
    auto online = mesh_.GetOnlinePeers();
    for (const auto& p : online) {
        StartOutgoingFileTransfer(p.id, FileTransferMode::ClipPaste, paths_utf8);
    }
}

void MainWindow::StartOutgoingFileTransfer(uint64_t peer_id, FileTransferMode mode, const std::vector<std::string>& paths_utf8) {
    uint64_t tid = next_transfer_id_.fetch_add(1);
    std::lock_guard<std::mutex> lock(send_threads_mutex_);
    send_threads_.emplace_back([this, tid, peer_id, mode, paths_utf8]() {
        file_sender_.SendFiles(
            tid, peer_id, mode, paths_utf8,
            [this, peer_id](MsgType type, const uint8_t* body, size_t len) {
                return mesh_.SendData(peer_id, type, body, len);
            },
            [this](const FileTransferProgress& prog) {
                OnTransferProgressAsync(prog);
            });
    });
}

void MainWindow::OnTransferProgressAsync(const FileTransferProgress& p) {
    if (shutting_down_.load() || !hwnd_) return;
    auto* copy = new FileTransferProgress(p);
    if (!PostMessageW(hwnd_, WM_BKVM_PROGRESS, 0, reinterpret_cast<LPARAM>(copy))) {
        delete copy;
    }
}

void MainWindow::OnTransferReceiveCompleteAsync(const FileTransferProgress& p) {
    if (shutting_down_.load() || !hwnd_) return;
    auto* copy = new FileTransferProgress(p);
    if (!PostMessageW(hwnd_, WM_BKVM_RECV_DONE, 0, reinterpret_cast<LPARAM>(copy))) {
        delete copy;
    }
}

void MainWindow::HandleEdgeDragEvent(uint64_t target_id) {
    std::vector<std::string> files;
    if (win::TryGetDraggedExplorerFiles(files) && !files.empty()) {
        win::SendEscapeKey();
        Logger::Instance().Info("检测到边缘拖拽，开始传输 " + std::to_string(files.size()) + " 个项目...");
        StartOutgoingFileTransfer(target_id, FileTransferMode::DragDrop, files);
    }
}

void MainWindow::ApplyPendingClipboard() {
    std::vector<PendingClip> batch;
    {
        std::lock_guard<std::mutex> lock(pending_clip_mutex_);
        batch.swap(pending_clips_);
    }
    for (const auto& pc : batch) {
        if (pc.kind == PendingClip::Text) {
            clipboard_.SetTextUtf8(pc.text);
        } else if (pc.kind == PendingClip::ImageDib) {
            clipboard_.SetImageDib(pc.dib);
        } else if (pc.kind == PendingClip::Files) {
            clipboard_.SetFilesUtf8(pc.files);
        }
    }
}

void MainWindow::RefreshDevicesUI() {
    auto online_peers = mesh_.GetOnlinePeers();
    auto discovered = discovery_.GetDiscoveredPeers();

    // Local info header
    std::string local_ips = JoinIps(net::GetLocalIPv4Addresses());
    std::string info = std::string(str::kLocalMachine) + cfg_.machine_name + "  |  IP: " + local_ips;
    SetWindowTextW(lbl_local_info_, win::Utf8ToWide(info).c_str());

    // Build layout slots
    std::vector<MachineInfo> slots;
    for (uint64_t id : layout_.BuildSlots(kMaxMachines)) {
        MachineInfo mi;
        mi.id = id;
        if (id == cfg_.machine_id) {
            mi.name = cfg_.machine_name;
            mi.ip = local_ips;
            mi.online = true;
        } else {
            mi.name = "设备 " + std::to_string(id % 10000);
            mi.online = false;
            for (const auto& p : online_peers) {
                if (p.id == id) {
                    mi = p;
                    break;
                }
            }
        }
        slots.push_back(mi);
    }

    uint64_t active_id = cfg_.machine_id;
    if (engine_.GetFocusMode() == FocusMode::ControllingRemote) active_id = engine_.GetTargetId();
    layout_canvas_.SetData(cfg_.layout_mode, cfg_.machine_id, slots, active_id);

    // Discovered / connected listbox
    SendMessageW(list_devices_, LB_RESETCONTENT, 0, 0);
    for (const auto& p : online_peers) {
        std::string line = "[已连接] " + p.name + "  (" + p.ip + ":" + std::to_string(p.port) + ")";
        SendMessageW(list_devices_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(line).c_str()));
    }
    for (const auto& dp : discovered) {
        if (mesh_.IsPeerConnected(dp.machine_id)) continue;
        std::string status = dp.auth_ok ? "[发现·连接中] " : "[安全码不匹配] ";
        std::string line = status + dp.name + "  (" + dp.ip + ":" + std::to_string(dp.tcp_port) + ")";
        SendMessageW(list_devices_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(line).c_str()));
    }
    if (online_peers.empty() && discovered.empty()) {
        std::string line = "暂未发现其他设备，请确认所有电脑运行本软件且在同一局域网。";
        SendMessageW(list_devices_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(line).c_str()));
    }

    UpdateTrayTooltip();
}

void MainWindow::UpdateTrayTooltip() {
    auto peers = mesh_.GetOnlinePeers();
    std::string tip = cfg_.enable_sharing
        ? ("无界键鼠 - 已连接 " + std::to_string(peers.size()) + " 台设备")
        : "无界键鼠 - 已暂停";
    tray_.UpdateTooltip(tip);
}

void MainWindow::RefreshLogFull() {
    std::string txt = Logger::Instance().GetAllText();
    SetWindowTextW(edit_log_, win::Utf8ToWide(txt).c_str());
    int len = GetWindowTextLengthW(edit_log_);
    SendMessageW(edit_log_, EM_SETSEL, len, len);
    SendMessageW(edit_log_, EM_SCROLLCARET, 0, 0);
}

void MainWindow::AppendLogLine(const std::string& line) {
    if (current_tab_ != 3) return;
    int len = GetWindowTextLengthW(edit_log_);
    SendMessageW(edit_log_, EM_SETSEL, len, len);
    std::wstring add = (len > 0 ? L"\r\n" : L"") + win::Utf8ToWide(line);
    SendMessageW(edit_log_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(add.c_str()));
    SendMessageW(edit_log_, EM_SCROLLCARET, 0, 0);
}

void MainWindow::CopyTextToClipboardSimple(const std::string& text_utf8) {
    clipboard_.SetTextUtf8(text_utf8);
}

void MainWindow::BrowseReceiveDir() {
    BROWSEINFOW bi{};
    bi.hwndOwner = hwnd_;
    bi.lpszTitle = L"\u9009\u62E9\u8DE8\u5C4F\u6587\u4EF6\u63A5\u6536\u76EE\u5F55"; // 选择跨屏文件接收目录
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH] = {};
        if (SHGetPathFromIDListW(pidl, path)) {
            cfg_.receive_dir = win::WideToUtf8(path);
            SetWindowTextW(edit_recv_dir_, path);
            SaveConfig(config_path_utf8_, cfg_);
        }
        CoTaskMemFree(pidl);
    }
}

void MainWindow::SaveAndSyncConfig() {
    cfg_.enable_sharing = (SendMessageW(chk_enable_sharing_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.avoid_corners = (SendMessageW(chk_avoid_corners_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.share_clipboard_text = (SendMessageW(chk_clip_text_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.share_clipboard_image = (SendMessageW(chk_clip_image_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.share_files = (SendMessageW(chk_clip_files_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.enable_edge_drag_drop = (SendMessageW(chk_edge_drag_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.layout_order = layout_.Order();
    SaveConfig(config_path_utf8_, cfg_);
    UpdateTrayTooltip();
}

void MainWindow::OnCommand(int id, int, HWND) {
    switch (id) {
        case ID_BTN_GEN_KEY: {
            std::string nk = crypto::GenerateSecurityKey(16);
            SetWindowTextW(edit_sec_key_, win::Utf8ToWide(nk).c_str());
            break;
        }
        case ID_BTN_COPY_KEY: {
            wchar_t buf[256] = {};
            GetWindowTextW(edit_sec_key_, buf, 256);
            CopyTextToClipboardSimple(win::WideToUtf8(buf));
            Logger::Instance().Info("已复制安全码到剪贴板。");
            break;
        }
        case ID_BTN_APPLY_KEY: {
            wchar_t buf[256] = {};
            GetWindowTextW(edit_sec_key_, buf, 256);
            ApplySecurityKey(win::WideToUtf8(buf));
            break;
        }
        case ID_RADIO_ROW:
            cfg_.layout_mode = LayoutMode::Row1x4;
            layout_.SetMode(cfg_.layout_mode);
            SaveConfig(config_path_utf8_, cfg_);
            RefreshDevicesUI();
            break;
        case ID_RADIO_GRID:
            cfg_.layout_mode = LayoutMode::Grid2x2;
            layout_.SetMode(cfg_.layout_mode);
            SaveConfig(config_path_utf8_, cfg_);
            RefreshDevicesUI();
            break;
        case ID_BTN_RESCAN:
            ReconnectAll();
            RefreshDevicesUI();
            break;

        case ID_CHK_ENABLE_SHARING:
        case ID_CHK_AVOID_CORNERS:
        case ID_CHK_CLIP_TEXT:
        case ID_CHK_CLIP_IMAGE:
        case ID_CHK_CLIP_FILES:
        case ID_CHK_EDGE_DRAG:
            SaveAndSyncConfig();
            break;
        case ID_CHK_AUTOSTART: {
            bool on = (SendMessageW(chk_autostart_, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (win::SetAutoStartEnabled(on)) {
                cfg_.auto_start = on;
                SaveConfig(config_path_utf8_, cfg_);
            } else {
                SendMessageW(chk_autostart_, BM_SETCHECK, on ? BST_UNCHECKED : BST_CHECKED, 0);
            }
            break;
        }
        case ID_BTN_BROWSE_RECV:
            BrowseReceiveDir();
            break;
        case ID_BTN_OPEN_RECV:
            win::OpenFolderInExplorer(cfg_.receive_dir);
            break;
        case ID_BTN_RUN_ADMIN:
            if (win::RestartAsAdmin()) {
                shutting_down_ = true;
                DestroyWindow(hwnd_);
            }
            break;

        case ID_BTN_SAVE_NET: {
            wchar_t ub[32] = {}, tb[32] = {};
            GetWindowTextW(edit_udp_port_, ub, 32);
            GetWindowTextW(edit_tcp_port_, tb, 32);
            int up = _wtoi(ub);
            int tp = _wtoi(tb);
            if (up <= 0 || up > 65535 || tp <= 0 || tp > 65535) {
                MessageBoxW(hwnd_, L"\u7AEF\u53E3\u53F7\u5FC5\u987B\u5728 1 ~ 65535 \u4E4B\u95F4\u3002",
                            win::Utf8ToWide(str::kAppName).c_str(), MB_ICONWARNING | MB_OK);
                break;
            }
            cfg_.udp_port = static_cast<uint16_t>(up);
            cfg_.tcp_port = static_cast<uint16_t>(tp);
            SaveConfig(config_path_utf8_, cfg_);
            StopNetworkServices();
            StartNetworkServices();
            Logger::Instance().Info("端口设置已保存，网络服务已重启。");
            break;
        }
        case ID_BTN_FIREWALL: {
            if (win::AddFirewallRules(cfg_.udp_port, cfg_.tcp_port)) {
                MessageBoxW(hwnd_, L"\u5DF2\u6210\u529F\u6DFB\u52A0 Windows \u9632\u706B\u5899\u653E\u884C\u89C4\u5219\u3002",
                            win::Utf8ToWide(str::kAppName).c_str(), MB_ICONINFORMATION | MB_OK);
            } else {
                MessageBoxW(hwnd_, L"\u6DFB\u52A0\u9632\u706B\u5899\u89C4\u5219\u5931\u8D25\uFF0C\u8BF7\u4EE5\u7BA1\u7406\u5458\u8EAB\u4EFD\u91CD\u8BD5\u3002",
                            win::Utf8ToWide(str::kAppName).c_str(), MB_ICONWARNING | MB_OK);
            }
            break;
        }
        case ID_BTN_ADD_MANUAL: {
            wchar_t buf[256] = {};
            GetWindowTextW(edit_manual_ip_, buf, 256);
            std::string spec = win::WideToUtf8(buf);
            std::string host;
            uint16_t port = cfg_.tcp_port;
            if (net::ParseHostPort(spec, cfg_.tcp_port, host, port)) {
                std::string norm = host + ":" + std::to_string(port);
                if (std::find(cfg_.manual_peers.begin(), cfg_.manual_peers.end(), norm) == cfg_.manual_peers.end()) {
                    cfg_.manual_peers.push_back(norm);
                    SendMessageW(list_manual_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(norm).c_str()));
                    SetWindowTextW(edit_manual_ip_, L"");
                    SaveConfig(config_path_utf8_, cfg_);
                    mesh_.UpdateManualPeers(cfg_.manual_peers);
                    mesh_.ConnectToPeer(host, port, 0);
                }
            }
            break;
        }
        case ID_BTN_DEL_MANUAL: {
            int sel = static_cast<int>(SendMessageW(list_manual_, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(cfg_.manual_peers.size())) {
                SendMessageW(list_manual_, LB_DELETESTRING, sel, 0);
                cfg_.manual_peers.erase(cfg_.manual_peers.begin() + sel);
                SaveConfig(config_path_utf8_, cfg_);
                mesh_.UpdateManualPeers(cfg_.manual_peers);
            }
            break;
        }

        case ID_BTN_CLEAR_LOG:
            Logger::Instance().Clear();
            SetWindowTextW(edit_log_, L"");
            break;
        case ID_BTN_COPY_LOG:
            CopyTextToClipboardSimple(Logger::Instance().GetAllText());
            break;

        // Tray menu actions
        case IDM_TRAY_OPEN:
            ShowWindow(hwnd_, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd_);
            break;
        case IDM_TRAY_TOGGLE:
            cfg_.enable_sharing = !cfg_.enable_sharing;
            SendMessageW(chk_enable_sharing_, BM_SETCHECK, cfg_.enable_sharing ? BST_CHECKED : BST_UNCHECKED, 0);
            SaveConfig(config_path_utf8_, cfg_);
            if (!cfg_.enable_sharing && engine_.GetFocusMode() == FocusMode::ControllingRemote) {
                HandleEmergencyEscape();
            }
            UpdateTrayTooltip();
            break;
        case IDM_TRAY_RECONNECT:
            ReconnectAll();
            break;
        case IDM_TRAY_OPEN_RECV:
            win::OpenFolderInExplorer(cfg_.receive_dir);
            break;
        case IDM_TRAY_RUN_ADMIN:
            if (win::RestartAsAdmin()) {
                shutting_down_ = true;
                DestroyWindow(hwnd_);
            }
            break;
        case IDM_TRAY_EXIT:
            shutting_down_ = true;
            DestroyWindow(hwnd_);
            break;
        default:
            break;
    }
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<MainWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->HandleMessage(msg, wParam, lParam);
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lParam);
            if (nm && nm->idFrom == ID_TAB && nm->code == TCN_SELCHANGE) {
                ShowTab(TabCtrl_GetCurSel(tab_ctrl_));
            }
            return 0;
        }
        case WM_COMMAND:
            OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
            return 0;
        case WM_TIMER:
            if (wParam == kTimerRefresh) {
                RefreshDevicesUI();
            }
            return 0;
        case WM_CLOSE:
            if (!shutting_down_.load()) {
                ShowWindow(hwnd_, SW_HIDE);
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd_, kTimerRefresh);
            tray_.Destroy();
            PostQuitMessage(0);
            return 0;

        case WM_BKVM_TRAY:
            if (lParam == WM_LBUTTONDBLCLK || lParam == WM_LBUTTONUP) {
                ShowWindow(hwnd_, SW_SHOWNORMAL);
                SetForegroundWindow(hwnd_);
            } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                tray_.ShowContextMenu(cfg_.enable_sharing, win::IsRunningAsAdmin());
            }
            return 0;
        case WM_BKVM_SHOW_WINDOW:
            ShowWindow(hwnd_, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd_);
            return 0;
        case WM_BKVM_REFRESH_UI:
            RefreshDevicesUI();
            return 0;
        case WM_BKVM_LOG_APPEND: {
            auto* line = reinterpret_cast<std::string*>(lParam);
            if (line) {
                AppendLogLine(*line);
                delete line;
            }
            return 0;
        }
        case WM_BKVM_PROGRESS: {
            auto* p = reinterpret_cast<FileTransferProgress*>(lParam);
            if (p) {
                progress_popup_.UpdateProgress(*p);
                delete p;
            }
            return 0;
        }
        case WM_BKVM_RECV_DONE: {
            auto* p = reinterpret_cast<FileTransferProgress*>(lParam);
            if (p) {
                if (p->finished && !p->output_paths.empty()) {
                    if (p->mode == FileTransferMode::ClipPaste) {
                        clipboard_.SetFilesUtf8(p->output_paths);
                        Logger::Instance().Info("已接收剪贴板文件，现在可直接 Ctrl+V 粘贴。");
                    } else {
                        tray_.ShowBalloon(str::kAppName, "已接收 " + std::to_string(p->files_done) + " 个文件，点击进度窗可打开目录。");
                        Logger::Instance().Info("已接收拖拽文件至：" + p->target_dir);
                    }
                }
                delete p;
            }
            return 0;
        }
        case WM_BKVM_EDGE_DRAG: {
            auto* tid = reinterpret_cast<uint64_t*>(lParam);
            if (tid) {
                HandleEdgeDragEvent(*tid);
                delete tid;
            }
            return 0;
        }
        case WM_BKVM_CURSOR_BEGIN:
            hook_.BeginCaptureCursor();
            return 0;
        case WM_BKVM_CURSOR_END: {
            auto* pt = reinterpret_cast<Point2D*>(lParam);
            ScreenRect vs = win::GetVirtualScreenRect();
            Point2D restore = pt ? *pt : Point2D{vs.left + vs.width / 2, vs.top + vs.height / 2};
            delete pt;
            hook_.EndCaptureCursor(restore);
            return 0;
        }
        case WM_BKVM_CLIP_APPLY:
            ApplyPendingClipboard();
            return 0;
        default:
            return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}

int MainWindow::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

} // namespace ui
} // namespace bkvm
