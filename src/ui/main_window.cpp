#include "ui/main_window.h"
#include "core/config.h"
#include "core/logger.h"
#include "core/protocol.h"
#include "net/socket_util.h"
#include "ui/resource.h"
#include "ui/strings_zh_cn.h"
#include "win/context_menu.h"
#include "win/dpi.h"
#include "win/input_inject.h"
#include "win/service_win.h"
#include "win/system_win.h"
#include "win/utf8_util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <commctrl.h>
#include <shlobj.h>

namespace bkvm {
namespace ui {

namespace {

enum CtrlId {
    ID_TAB = 100,
    ID_EDIT_ALIAS,
    ID_BTN_SAVE_ALIAS,
    ID_EDIT_KEY,
    ID_BTN_GEN_KEY,
    ID_BTN_COPY_KEY,
    ID_BTN_APPLY_KEY,
    ID_BTN_INVITE_GROUP,
    ID_RADIO_ROW,
    ID_RADIO_GRID,
    ID_BTN_RESCAN,

    ID_CHK_ENABLE_SHARING,
    ID_CHK_CLIP_TEXT,
    ID_CHK_CLIP_IMAGE,
    ID_CHK_CLIP_FILES,
    ID_CHK_FOCUS_GLOW,
    ID_BTN_BROWSE_RECV,
    ID_BTN_OPEN_RECV,
    ID_CHK_AUTOSTART,
    ID_BTN_SVC_INSTALL,
    ID_BTN_SVC_START,
    ID_BTN_SVC_STOP,
    ID_BTN_SVC_UNINSTALL,
    ID_BTN_RUN_ADMIN,

    ID_BTN_SAVE_NET,
    ID_BTN_FIREWALL,
    ID_BTN_ADD_MANUAL,
    ID_BTN_UPDATE_MANUAL,
    ID_BTN_DEL_MANUAL,
    ID_BTN_PROBE_MANUAL,
    ID_LIST_MANUAL,

    ID_BTN_CLEAR_LOG,
    ID_BTN_COPY_LOG,
};

constexpr UINT_PTR kTimerRefresh = 10;
constexpr UINT_PTR kTimerSendBatch = 11;

std::string JoinIps(const std::vector<std::string>& ips) {
    if (ips.empty()) return "127.0.0.1";
    std::string out;
    for (size_t i = 0; i < ips.size(); ++i) {
        if (i > 0) out += ", ";
        out += ips[i];
    }
    return out;
}

bool IsPathInsideDir(const std::string& path_utf8, const std::string& dir_utf8) {
    if (path_utf8.empty() || dir_utf8.empty()) return false;
    std::string p = path_utf8;
    std::string d = dir_utf8;
    std::replace(p.begin(), p.end(), '/', '\\');
    std::replace(d.begin(), d.end(), '/', '\\');
    std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    std::transform(d.begin(), d.end(), d.begin(), [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    while (d.size() > 1 && d.back() == '\\') d.pop_back();
    if (p.size() < d.size()) return false;
    if (p.compare(0, d.size(), d) != 0) return false;
    return p.size() == d.size() || p[d.size()] == '\\';
}

void MaybeWarnStandaloneUipiBlock() {
    if (GetLastError() != ERROR_ACCESS_DENIED) return;
    static std::atomic<DWORD> last_warn_tick{0};
    DWORD now = GetTickCount();
    DWORD prev = last_warn_tick.load();
    if (prev == 0 || now - prev > 30000) {
        if (last_warn_tick.compare_exchange_strong(prev, now)) {
            Logger::Instance().Warn("独立模式下输入注入被系统拦截（可能处于 UAC 安全桌面或高权限管理员窗口）。请在「跨屏与共享」中安装后台服务，或以管理员身份重启。");
        }
    }
}

std::string FormatSizeZh(uint64_t bytes) {
    char buf[64];
    if (bytes >= 1024ULL * 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", double(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", double(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

} // namespace

MainWindow::~MainWindow() {
    shutting_down_ = true;
    win::ClearExplorerContextMenu();
    StopHookThread();
    clipboard_.Stop();
    file_sender_.CancelAll();
    StopNetCtrlThread();
    ipc_.Disconnect();
    StopNetworkServices();
    {
        std::lock_guard<std::mutex> lock(send_threads_mutex_);
        for (auto& t : send_threads_) {
            if (t.joinable()) t.join();
        }
        send_threads_.clear();
    }
    Logger::Instance().SetListener(nullptr);
    focus_overlay_.Destroy();
    progress_popup_.Destroy();
    tray_.Destroy();
    if (tray_icon_) {
        DestroyIcon(tray_icon_);
        tray_icon_ = nullptr;
    }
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
    tray_icon_ = static_cast<HICON>(LoadImageW(
        hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));

    // Clean PasteStage on startup
    CleanupDirectoryContents(win::GetPasteStageDirUtf8());

    // Load config
    config_path_utf8_ = win::GetAppDataConfigPathUtf8();
    LoadConfig(config_path_utf8_, cfg_);
    EnsureConfigDefaults(cfg_, win::GetLocalComputerNameUtf8());
    if (cfg_.receive_dir.empty() || IsPathInsideDir(cfg_.receive_dir, win::GetClipCacheDirUtf8())) {
        cfg_.receive_dir = win::GetDefaultReceiveDirUtf8();
    }
    win::EnsureDirectoryExistsUtf8(cfg_.receive_dir);
    win::CreateDesktopShortcutToDir(cfg_.receive_dir, false);
    cfg_.auto_start = win::IsAutoStartEnabled();
    SaveConfig(config_path_utf8_, cfg_);

    master_key_ = crypto::DeriveMasterKey(cfg_.security_key);
    layout_.SetMode(cfg_.layout_mode);
    layout_.SetOrder(cfg_.layout_order);
    layout_.SetVersion(cfg_.layout_version);
    layout_.EnsureMachine(cfg_.machine_id);
    last_ips_key_ = JoinIps(net::GetLocalIPv4Addresses());

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hIcon = app_icon_;
    wc.hIconSm = tray_icon_ ? tray_icon_ : app_icon_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = WindowClassName();
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0, WindowClassName(), win::Utf8ToWide(str::kAppTitle).c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 760, 620,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    int win_w = win::ScaleByDpi(760, dpi);
    int win_h = win::ScaleByDpi(620, dpi);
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

    // Tray, focus overlay & progress popup
    tray_.Create(hwnd_, tray_icon_ ? tray_icon_ : app_icon_, WM_BKVM_TRAY, str::kAppName);
    focus_overlay_.Create(hinst_);
    progress_popup_.Create(hinst_, font_);
    progress_popup_.SetCancelCallback([this](uint64_t tid, bool is_sending) {
        if (using_service_.load()) {
            ByteWriter w;
            w.WriteU64(tid);
            ipc_.Send(win::IpcType::CancelTransfer, w.Data().data(), w.Data().size());
            return;
        }
        if (is_sending) {
            file_sender_.Cancel(tid);
        } else {
            file_receiver_.CancelActive(tid);
            ByteWriter w;
            w.WriteU64(tid);
            mesh_.BroadcastControl(MsgType::FileTransferCancel, w.Data().data(), w.Data().size());
        }
    });

    // File receiver callbacks (standalone)
    file_receiver_.SetCallbacks(
        [this](const FileTransferProgress& p) { OnTransferProgressAsync(p); },
        [this](const FileTransferProgress& p) { OnTransferReceiveCompleteAsync(p); });

    // Start clipboard monitor (runs in interactive desktop session for both modes)
    win::ClipboardCallbacks ccb;
    ccb.on_text = [this](const std::string& t) { OnLocalClipboardText(t); };
    ccb.on_image_dib = [this](const std::vector<uint8_t>& d) { OnLocalClipboardImage(d); };
    ccb.on_files = [this](const std::vector<std::string>& p) { OnLocalClipboardFiles(p); };
    ccb.on_offer_invalidated = [this]() { NotifyServiceOfferActive(false); };
    clipboard_.Start(hinst_, ccb);

    // Optional service mode: attach if BorderlessKVMService is running, otherwise run standalone
    if (TryAttachService()) {
        Logger::Instance().Info("已连接开机锁屏后台服务 (BorderlessKVMService)。");
        PushConfigToService();
    } else {
        StartNetCtrlThread();
        StartNetworkServices();
        StartHookThread();
    }

    RefreshServiceStatusUI();
    RefreshDevicesUI();
    UpdateTrayTooltipAndIcon();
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
    const int oy = sc(46);
    const int content_w = cw - sc(48);

    // ---- Tab 0: Devices & Layout ----
    lbl_local_info_ = make_ctrl(L"STATIC", "", SS_LEFT, ox, oy, content_w, sc(20), 0, tab0_ctrls_);

    make_ctrl(L"STATIC", str::kAliasLabel, SS_LEFT, ox, oy + sc(26), sc(76), sc(20), 0, tab0_ctrls_);
    edit_alias_ = make_ctrl(L"EDIT", cfg_.machine_name, WS_BORDER | ES_AUTOHSCROLL,
                            ox + sc(78), oy + sc(23), sc(200), sc(24), ID_EDIT_ALIAS, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnSaveAlias, BS_PUSHBUTTON,
              ox + sc(286), oy + sc(22), sc(90), sc(26), ID_BTN_SAVE_ALIAS, tab0_ctrls_);

    make_ctrl(L"STATIC", str::kSecurityKeyLabel, SS_LEFT, ox, oy + sc(56), sc(280), sc(20), 0, tab0_ctrls_);
    edit_sec_key_ = make_ctrl(L"EDIT", cfg_.security_key, WS_BORDER | ES_AUTOHSCROLL,
                              ox, oy + sc(76), sc(210), sc(25), ID_EDIT_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnGenKey, BS_PUSHBUTTON, ox + sc(218), oy + sc(75), sc(84), sc(27), ID_BTN_GEN_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnCopyKey, BS_PUSHBUTTON, ox + sc(308), oy + sc(75), sc(60), sc(27), ID_BTN_COPY_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnApplyKey, BS_PUSHBUTTON, ox + sc(374), oy + sc(75), sc(96), sc(27), ID_BTN_APPLY_KEY, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnInviteGroup, BS_PUSHBUTTON, ox + sc(478), oy + sc(75), content_w - sc(478), sc(27), ID_BTN_INVITE_GROUP, tab0_ctrls_);

    make_ctrl(L"STATIC", str::kLayoutLabel, SS_LEFT, ox, oy + sc(112), sc(340), sc(20), 0, tab0_ctrls_);
    radio_row_ = make_ctrl(L"BUTTON", str::kRadioRow1x4, BS_AUTORADIOBUTTON | WS_GROUP,
                           ox + sc(360), oy + sc(110), sc(150), sc(22), ID_RADIO_ROW, tab0_ctrls_);
    radio_grid_ = make_ctrl(L"BUTTON", str::kRadioGrid2x2, BS_AUTORADIOBUTTON,
                            ox + sc(518), oy + sc(110), sc(140), sc(22), ID_RADIO_GRID, tab0_ctrls_);
    SendMessageW(cfg_.layout_mode == LayoutMode::Grid2x2 ? radio_grid_ : radio_row_, BM_SETCHECK, BST_CHECKED, 0);

    layout_canvas_.Create(hwnd_, hinst_, ox, oy + sc(136), content_w, sc(166), font_);
    layout_canvas_.SetReorderCallback([this](size_t from, size_t to) {
        {
            std::lock_guard<std::mutex> lk(layout_mutex_);
            layout_.ReorderSlot(from, to);
            layout_.BumpVersion();
            cfg_.layout_order = layout_.Order();
            cfg_.layout_version = layout_.Version();
        }
        SaveConfig(config_path_utf8_, cfg_);
        if (using_service_.load()) PushConfigToService();
        else BroadcastLayoutSync(0);
        Logger::Instance().Info("已更新屏幕排列顺序并同步给其他在线设备。");
        RefreshDevicesUI();
    });
    layout_canvas_.SetRemovePeerCallback([this](uint64_t peer_id, const std::string& name, bool) {
        KickPeerFromGroup(peer_id, name);
    });
    tab0_ctrls_.push_back(layout_canvas_.Handle());

    lbl_layout_hint_ = make_ctrl(L"STATIC", str::kLayoutPhysicalHint, SS_LEFT,
                                 ox, oy + sc(308), content_w, sc(32), 0, tab0_ctrls_);

    make_ctrl(L"STATIC", str::kDiscoveredLabel, SS_LEFT, ox, oy + sc(346), sc(280), sc(20), 0, tab0_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnRescan, BS_PUSHBUTTON, ox + content_w - sc(136), oy + sc(342), sc(136), sc(26), ID_BTN_RESCAN, tab0_ctrls_);
    list_devices_ = make_ctrl(L"LISTBOX", "", WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                              ox, oy + sc(372), content_w, sc(132), 0, tab0_ctrls_);

    // ---- Tab 1: Sharing settings ----
    int sy = oy + sc(6);
    chk_enable_sharing_ = make_ctrl(L"BUTTON", str::kChkEnableSharing, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_ENABLE_SHARING, tab1_ctrls_); sy += sc(30);
    chk_clip_text_ = make_ctrl(L"BUTTON", str::kChkClipText, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_CLIP_TEXT, tab1_ctrls_); sy += sc(30);
    chk_clip_image_ = make_ctrl(L"BUTTON", str::kChkClipImage, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_CLIP_IMAGE, tab1_ctrls_); sy += sc(30);
    chk_clip_files_ = make_ctrl(L"BUTTON", str::kChkClipFiles, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_CLIP_FILES, tab1_ctrls_); sy += sc(30);
    chk_focus_glow_ = make_ctrl(L"BUTTON", str::kChkFocusGlow, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_FOCUS_GLOW, tab1_ctrls_); sy += sc(34);

    make_ctrl(L"STATIC", str::kTransferDirLabel, SS_LEFT, ox, sy, content_w, sc(20), 0, tab1_ctrls_); sy += sc(22);
    edit_recv_dir_ = make_ctrl(L"EDIT", cfg_.receive_dir, WS_BORDER | ES_AUTOHSCROLL | ES_READONLY,
                               ox, sy, content_w - sc(188), sc(25), 0, tab1_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnBrowse, BS_PUSHBUTTON, ox + content_w - sc(180), sy - 1, sc(84), sc(27), ID_BTN_BROWSE_RECV, tab1_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnOpenDir, BS_PUSHBUTTON, ox + content_w - sc(88), sy - 1, sc(88), sc(27), ID_BTN_OPEN_RECV, tab1_ctrls_);
    sy += sc(36);

    chk_autostart_ = make_ctrl(L"BUTTON", str::kChkAutoStart, BS_AUTOCHECKBOX, ox, sy, content_w, sc(24), ID_CHK_AUTOSTART, tab1_ctrls_); sy += sc(36);

    lbl_service_state_ = make_ctrl(L"STATIC", str::kServiceLabel, SS_LEFT, ox, sy, content_w, sc(20), 0, tab1_ctrls_); sy += sc(24);
    btn_svc_install_ = make_ctrl(L"BUTTON", str::kBtnSvcInstall, BS_PUSHBUTTON, ox, sy, sc(88), sc(26), ID_BTN_SVC_INSTALL, tab1_ctrls_);
    btn_svc_start_ = make_ctrl(L"BUTTON", str::kBtnSvcStart, BS_PUSHBUTTON, ox + sc(96), sy, sc(68), sc(26), ID_BTN_SVC_START, tab1_ctrls_);
    btn_svc_stop_ = make_ctrl(L"BUTTON", str::kBtnSvcStop, BS_PUSHBUTTON, ox + sc(172), sy, sc(68), sc(26), ID_BTN_SVC_STOP, tab1_ctrls_);
    btn_svc_uninstall_ = make_ctrl(L"BUTTON", str::kBtnSvcUninstall, BS_PUSHBUTTON, ox + sc(248), sy, sc(88), sc(26), ID_BTN_SVC_UNINSTALL, tab1_ctrls_);
    sy += sc(40);

    bool is_admin = win::IsRunningAsAdmin();
    lbl_admin_state_ = make_ctrl(L"STATIC", is_admin ? str::kAdminYes : str::kAdminNo, SS_LEFT, ox, sy, content_w - sc(200), sc(20), 0, tab1_ctrls_);
    btn_run_admin_ = make_ctrl(L"BUTTON", str::kBtnRunAdmin, BS_PUSHBUTTON, ox + content_w - sc(190), sy - sc(3), sc(190), sc(27), ID_BTN_RUN_ADMIN, tab1_ctrls_);
    if (is_admin) EnableWindow(btn_run_admin_, FALSE);

    SendMessageW(chk_enable_sharing_, BM_SETCHECK, cfg_.enable_sharing ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_clip_text_, BM_SETCHECK, cfg_.share_clipboard_text ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_clip_image_, BM_SETCHECK, cfg_.share_clipboard_image ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_clip_files_, BM_SETCHECK, cfg_.share_files ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chk_focus_glow_, BM_SETCHECK, cfg_.show_focus_glow ? BST_CHECKED : BST_UNCHECKED, 0);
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
    edit_manual_ip_ = make_ctrl(L"EDIT", "", WS_BORDER | ES_AUTOHSCROLL, ox, ny, content_w - sc(372), sc(26), 0, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnAdd, BS_PUSHBUTTON, ox + content_w - sc(362), ny - 1, sc(70), sc(28), ID_BTN_ADD_MANUAL, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnUpdate, BS_PUSHBUTTON, ox + content_w - sc(284), ny - 1, sc(84), sc(28), ID_BTN_UPDATE_MANUAL, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnRemove, BS_PUSHBUTTON, ox + content_w - sc(192), ny - 1, sc(84), sc(28), ID_BTN_DEL_MANUAL, tab2_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnProbe, BS_PUSHBUTTON, ox + content_w - sc(100), ny - 1, sc(100), sc(28), ID_BTN_PROBE_MANUAL, tab2_ctrls_);
    ny += sc(38);

    list_manual_ = make_ctrl(L"LISTBOX", "", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, ox, ny, content_w, sc(280), ID_LIST_MANUAL, tab2_ctrls_);
    for (const auto& mp : cfg_.manual_peers) {
        SendMessageW(list_manual_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(mp).c_str()));
    }

    // ---- Tab 3: Status & logs ----
    lbl_status_summary_ = make_ctrl(L"STATIC", str::kStatusHint, SS_LEFT, ox, oy + sc(4), content_w, sc(24), 0, tab3_ctrls_);
    edit_log_ = make_ctrl(L"EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                          ox, oy + sc(32), content_w, sc(426), 0, tab3_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnClearLog, BS_PUSHBUTTON, ox, oy + sc(468), sc(100), sc(28), ID_BTN_CLEAR_LOG, tab3_ctrls_);
    make_ctrl(L"BUTTON", str::kBtnCopyLog, BS_PUSHBUTTON, ox + sc(112), oy + sc(468), sc(100), sc(28), ID_BTN_COPY_LOG, tab3_ctrls_);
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
    if (index == 1) RefreshServiceStatusUI();
    if (index == 3) RefreshLogFull();
}

void MainWindow::RefreshServiceStatusUI() {
    auto info = win::QueryServiceStatusInfo();
    std::string text = str::kServiceLabel;
    if (!info.installed) {
        text += "未安装（当前为独立模式，默认推荐）";
    } else if (info.running) {
        text += using_service_.load() ? "运行中（已连接服务，支持开机锁屏输入）" : "运行中（未连接管道）";
    } else {
        text += "已安装但未启动";
    }
    SetWindowTextW(lbl_service_state_, win::Utf8ToWide(text).c_str());
    EnableWindow(btn_svc_start_, info.installed && !info.running);
    EnableWindow(btn_svc_stop_, info.installed && info.running);
    EnableWindow(btn_svc_uninstall_, info.installed);
}

bool MainWindow::TryAttachService() {
    auto st = win::QueryServiceStatusInfo();
    if (!st.installed || !st.running) return false;
    bool ok = ipc_.Connect(
        4000,
        [this](win::IpcType t, const uint8_t* d, size_t l) { HandleIpcMessage(t, d, l); },
        [this]() {
            if (!shutting_down_.load() && hwnd_) {
                PostMessageW(hwnd_, WM_BKVM_IPC_DISCONNECT, 0, 0);
            }
        });
    if (ok) using_service_ = true;
    return ok;
}

void MainWindow::HandleIpcMessage(win::IpcType type, const uint8_t* data, size_t len) {
    switch (type) {
        case win::IpcType::Snapshot: {
            auto* copy = new std::vector<uint8_t>(data, data + len);
            if (!hwnd_ || !PostMessageW(hwnd_, WM_BKVM_IPC_SNAPSHOT, 0, reinterpret_cast<LPARAM>(copy))) {
                delete copy;
            }
            break;
        }
        case win::IpcType::LogLine: {
            std::string line(reinterpret_cast<const char*>(data), len);
            auto* copy = new std::string(line);
            if (!hwnd_ || !PostMessageW(hwnd_, WM_BKVM_LOG_APPEND, 0, reinterpret_cast<LPARAM>(copy))) {
                delete copy;
            }
            break;
        }
        case win::IpcType::FocusGlow: {
            if (hwnd_) PostMessageW(hwnd_, WM_BKVM_FOCUS_GLOW, 0, 0);
            break;
        }
        case win::IpcType::ClipTextRemote: {
            ByteReader r(data, len);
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
        case win::IpcType::ClipImageRemote: {
            ByteReader r(data, len);
            uint32_t sz = 0;
            if (r.ReadU32(sz) && sz > 0 && sz <= r.Remaining()) {
                std::vector<uint8_t> dib(data + (len - r.Remaining()), data + (len - r.Remaining()) + sz);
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
        case win::IpcType::FileClipOfferRemote: {
            ByteReader r(data, len);
            auto* info = new FileClipOfferInfo();
            uint32_t name_cnt = 0;
            if (r.ReadU64(info->from_id) && r.ReadU64(info->offer_id) &&
                r.ReadU64(info->total_bytes) && r.ReadU32(info->total_files) && r.ReadU32(name_cnt)) {
                for (uint32_t i = 0; i < name_cnt && i < 200; ++i) {
                    std::string rn;
                    if (!r.ReadString(rn, 512)) break;
                    info->root_names.push_back(rn);
                }
                if (!hwnd_ || !PostMessageW(hwnd_, WM_BKVM_FILE_OFFER, 0, reinterpret_cast<LPARAM>(info))) {
                    delete info;
                }
            } else {
                delete info;
            }
            break;
        }
        case win::IpcType::FileClipClearRemote: {
            clipboard_.ClearPendingOffer();
            NotifyServiceOfferActive(false);
            break;
        }
        case win::IpcType::PasteKeyPressed: {
            if (hwnd_) PostMessageW(hwnd_, WM_BKVM_PASTE_TRIGGER, 0, 0);
            break;
        }
        case win::IpcType::RemotePullCanceled: {
            if (hwnd_) PostMessageW(hwnd_, WM_BKVM_PULL_CANCELED, 0, 0);
            break;
        }
        case win::IpcType::TransferProgress: {
            ByteReader r(data, len);
            FileTransferProgress p;
            uint8_t is_send = 0, mode_u8 = 0, fin = 0, canc = 0, fail = 0;
            if (r.ReadU64(p.transfer_id) && r.ReadU64(p.peer_id) && r.ReadU8(is_send) && r.ReadU8(mode_u8) &&
                r.ReadString(p.current_name, 1024) && r.ReadU64(p.bytes_done) && r.ReadU64(p.total_bytes) &&
                r.ReadU32(p.files_done) && r.ReadU32(p.total_files) && r.ReadF64(p.bytes_per_sec) &&
                r.ReadU8(fin) && r.ReadU8(canc) && r.ReadU8(fail) && r.ReadString(p.error_message, 1024)) {
                p.is_sending = (is_send != 0);
                p.mode = (mode_u8 == 1) ? FileTransferMode::DragDrop : FileTransferMode::ClipPaste;
                p.finished = (fin != 0);
                p.canceled = (canc != 0);
                p.failed = (fail != 0);
                OnTransferProgressAsync(p);
            }
            break;
        }
        case win::IpcType::TransferComplete: {
            ByteReader r(data, len);
            FileTransferProgress p;
            uint8_t is_send = 0, mode_u8 = 0, fin = 0, canc = 0, fail = 0;
            uint32_t cnt = 0;
            if (r.ReadU64(p.transfer_id) && r.ReadU64(p.peer_id) && r.ReadU8(is_send) && r.ReadU8(mode_u8) &&
                r.ReadU8(fin) && r.ReadU8(canc) && r.ReadU8(fail) && r.ReadString(p.error_message, 1024) &&
                r.ReadString(p.target_dir, 1024) && r.ReadU32(cnt)) {
                p.is_sending = (is_send != 0);
                p.mode = (mode_u8 == 1) ? FileTransferMode::DragDrop : FileTransferMode::ClipPaste;
                p.finished = (fin != 0);
                p.canceled = (canc != 0);
                p.failed = (fail != 0);
                for (uint32_t i = 0; i < cnt && i < 4096; ++i) {
                    std::string op;
                    if (!r.ReadString(op, 4096)) break;
                    p.output_paths.push_back(op);
                }
                OnTransferReceiveCompleteAsync(p);
            }
            break;
        }
        case win::IpcType::GroupInviteReceived: {
            ByteReader r(data, len);
            auto* inv = new PendingInvite();
            if (r.ReadU64(inv->invite_id) && r.ReadU64(inv->inviter_id) && r.ReadU16(inv->tcp_port) &&
                r.ReadString(inv->sender_name, 128) && r.ReadString(inv->from_ip, 128) &&
                r.ReadString(inv->security_key, 128) && !inv->security_key.empty()) {
                if (!hwnd_ || shutting_down_.load() ||
                    !PostMessageW(hwnd_, WM_BKVM_GROUP_INVITE, 0, reinterpret_cast<LPARAM>(inv))) {
                    delete inv;
                }
            } else {
                delete inv;
            }
            break;
        }
        case win::IpcType::KickedFromGroup: {
            ByteReader r(data, len);
            std::string new_key;
            if (!r.ReadString(new_key, 128) || new_key.empty()) {
                new_key = crypto::GenerateSecurityKey(16);
            }
            auto* copy = new std::string(new_key);
            if (!hwnd_ || shutting_down_.load() ||
                !PostMessageW(hwnd_, WM_BKVM_KICKED_FROM_GROUP, 0, reinterpret_cast<LPARAM>(copy))) {
                delete copy;
            }
            break;
        }
        default:
            break;
    }
}

void MainWindow::ApplyServiceSnapshot(const std::vector<uint8_t>& data) {
    ByteReader r(data.data(), data.size());
    uint64_t mid = 0, lver = 0, target = 0, ctrl = 0;
    std::string name, key, ips;
    uint16_t up = 0, tp = 0;
    uint8_t mode_u8 = 0, focus_u8 = 0, enabled = 1, mismatch = 0, secure = 0;
    uint32_t ocnt = 0, pcnt = 0;
    std::vector<uint64_t> order;
    if (!r.ReadU64(mid) || !r.ReadString(name, 256) || !r.ReadString(key, 256) ||
        !r.ReadString(ips, 512) || !r.ReadU16(up) || !r.ReadU16(tp) ||
        !r.ReadU8(mode_u8) || !r.ReadU64(lver) || !r.ReadU32(ocnt) || ocnt > kMaxMachines) {
        return;
    }
    for (uint32_t i = 0; i < ocnt; ++i) {
        uint64_t id = 0;
        if (!r.ReadU64(id)) return;
        order.push_back(id);
    }
    if (!r.ReadU8(focus_u8) || !r.ReadU64(target) || !r.ReadU64(ctrl) ||
        !r.ReadU8(enabled) || !r.ReadU8(mismatch) || !r.ReadU8(secure) || !r.ReadU32(pcnt)) {
        return;
    }
    std::vector<MachineInfo> peers;
    for (uint32_t i = 0; i < pcnt && i < 64; ++i) {
        MachineInfo mi;
        uint8_t on = 0, aok = 0;
        if (!r.ReadU64(mi.id) || !r.ReadString(mi.name, 256) || !r.ReadString(mi.ip, 128) ||
            !r.ReadU16(mi.port) || !r.ReadU8(on) || !r.ReadU8(aok) || !r.ReadScreenRect(mi.virtual_screen)) {
            break;
        }
        mi.online = (on != 0);
        mi.auth_ok = (aok != 0);
        peers.push_back(mi);
    }

    uint64_t effective_mid = mid;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        if (mid != 0 && cfg_.machine_id != mid) {
            cfg_.machine_id = mid;
        }
        effective_mid = cfg_.machine_id;
    }
    {
        std::lock_guard<std::mutex> lk(svc_state_mutex_);
        svc_peers_ = std::move(peers);
        svc_focus_mode_ = static_cast<FocusMode>(focus_u8);
        svc_target_id_ = target;
        svc_controller_id_ = ctrl;
        svc_local_ips_ = ips;
        svc_auth_mismatch_ = (mismatch != 0);
        svc_secure_desktop_ = (secure != 0);
    }
    LayoutMode snap_mode = (mode_u8 == 1) ? LayoutMode::Grid2x2 : LayoutMode::Row1x4;
    bool mode_updated = false;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        if (lver >= layout_.Version() || layout_.Order().empty()) {
            layout_.SetMode(snap_mode);
            layout_.SetOrder(order);
            layout_.SetVersion(lver);
            if (effective_mid != 0) layout_.EnsureMachine(effective_mid);
            std::lock_guard<std::mutex> clk(cfg_mutex_);
            if (cfg_.layout_mode != layout_.Mode()) {
                cfg_.layout_mode = layout_.Mode();
                mode_updated = true;
            }
            cfg_.layout_order = layout_.Order();
            cfg_.layout_version = layout_.Version();
        } else if (effective_mid != 0) {
            layout_.EnsureMachine(effective_mid);
        }
    }
    if (mode_updated) {
        SendMessageW(radio_row_, BM_SETCHECK, snap_mode == LayoutMode::Row1x4 ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(radio_grid_, BM_SETCHECK, snap_mode == LayoutMode::Grid2x2 ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    RefreshDevicesUI();
}

void MainWindow::PushConfigToService() {
    if (!using_service_.load()) return;
    AppConfig c;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        c = cfg_;
    }
    LayoutMode mode;
    uint64_t lver = 0;
    std::vector<uint64_t> order;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        mode = layout_.Mode();
        lver = layout_.Version();
        order = layout_.Order();
    }

    ByteWriter w;
    w.WriteString(c.machine_name);
    w.WriteString(c.security_key);
    w.WriteU16(c.udp_port);
    w.WriteU16(c.tcp_port);
    w.WriteU8(mode == LayoutMode::Grid2x2 ? 1 : 0);
    w.WriteU64(lver);
    w.WriteU32(static_cast<uint32_t>(order.size()));
    for (uint64_t id : order) w.WriteU64(id);
    w.WriteU32(static_cast<uint32_t>(c.manual_peers.size()));
    for (const auto& mp : c.manual_peers) w.WriteString(mp);
    w.WriteU8(c.enable_sharing ? 1 : 0);
    w.WriteU8(c.share_clipboard_text ? 1 : 0);
    w.WriteU8(c.share_clipboard_image ? 1 : 0);
    w.WriteU8(c.share_files ? 1 : 0);
    w.WriteU8(c.show_focus_glow ? 1 : 0);
    w.WriteString(c.receive_dir);
    w.WriteString(win::GetPasteStageDirUtf8());
    ipc_.Send(win::IpcType::UpdateConfig, w.Data().data(), w.Data().size());
}

void MainWindow::StartNetCtrlThread() {
    if (net_ctrl_running_.load()) return;
    net_ctrl_running_ = true;
    net_ctrl_thread_ = std::thread(&MainWindow::NetCtrlThreadLoop, this);
}

void MainWindow::StopNetCtrlThread() {
    net_ctrl_running_ = false;
    net_ctrl_cv_.notify_all();
    if (net_ctrl_thread_.joinable()) {
        net_ctrl_thread_.join();
    }
}

void MainWindow::EnqueueNetCmd(const NetCmd& cmd) {
    {
        std::lock_guard<std::mutex> lk(net_ctrl_mutex_);
        net_ctrl_queue_.push_back(cmd);
    }
    net_ctrl_cv_.notify_one();
}

void MainWindow::NetCtrlThreadLoop() {
    while (net_ctrl_running_.load()) {
        NetCmd cmd;
        {
            std::unique_lock<std::mutex> lk(net_ctrl_mutex_);
            net_ctrl_cv_.wait(lk, [&]() {
                return !net_ctrl_queue_.empty() || !net_ctrl_running_.load();
            });
            if (!net_ctrl_running_.load()) break;
            cmd = std::move(net_ctrl_queue_.front());
            net_ctrl_queue_.pop_front();
        }

        if (cmd.kind == NetCmdKind::ApplyKey) {
            crypto::Key32 new_k = crypto::DeriveMasterKey(cmd.key);
            bool key_changed = false;
            uint64_t self_id = 0;
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                key_changed = (cfg_.security_key != cmd.key);
                cfg_.security_key = cmd.key;
                master_key_ = new_k;
                self_id = cfg_.machine_id;
            }
            if (key_changed) {
                {
                    std::lock_guard<std::mutex> plk(peers_mutex_);
                    peer_screens_.clear();
                }
                {
                    std::lock_guard<std::mutex> llk(layout_mutex_);
                    layout_.SetOrder({self_id});
                    layout_.SetVersion(0);
                    std::lock_guard<std::mutex> clk(cfg_mutex_);
                    cfg_.layout_order = layout_.Order();
                    cfg_.layout_version = 0;
                }
            }
            SaveConfig(config_path_utf8_, cfg_);
            StopNetworkServices();
            if (key_changed) {
                discovery_.ClearPeers();
            }
            if (!shutting_down_.load()) {
                StartNetworkServices();
                if (!cmd.invite_ip.empty() && cmd.invite_port > 0 && cmd.invite_peer_id != 0) {
                    mesh_.ConnectToPeer(cmd.invite_ip, cmd.invite_port, cmd.invite_peer_id);
                }
                Logger::Instance().Info("已异步应用新安全码并重启网络服务。");
            }
            if (hwnd_ && !shutting_down_.load()) PostMessageW(hwnd_, WM_BKVM_LAYOUT_CHANGED, 0, 0);
        } else if (cmd.kind == NetCmdKind::SavePorts) {
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                cfg_.udp_port = cmd.udp_port;
                cfg_.tcp_port = cmd.tcp_port;
            }
            SaveConfig(config_path_utf8_, cfg_);
            StopNetworkServices();
            if (!shutting_down_.load()) {
                StartNetworkServices();
                Logger::Instance().Info("端口设置已保存，网络服务已异步重启。");
            }
            if (hwnd_ && !shutting_down_.load()) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
        } else if (cmd.kind == NetCmdKind::Reconnect) {
            discovery_.SendBroadcastNow();
            for (const auto& dp : discovery_.GetDiscoveredPeers()) {
                if (dp.auth_ok && !mesh_.IsPeerConnected(dp.machine_id)) {
                    mesh_.ConnectToPeer(dp.ip, dp.tcp_port, dp.machine_id);
                }
            }
            if (hwnd_ && !shutting_down_.load()) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
        } else if (cmd.kind == NetCmdKind::InviteGroup) {
            std::vector<std::string> manuals;
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                manuals = cfg_.manual_peers;
            }
            discovery_.StartGroupInviteBroadcast(cmd.invite_id, cmd.key, 25000, manuals);
            Logger::Instance().Info("已发送局域网同组邀请广播（有效期 25 秒），等待其他电脑确认加入...");
        }
    }
}

void MainWindow::StartHookThread() {
    StopHookThread();
    {
        std::lock_guard<std::mutex> lk(hook_init_mutex_);
        hook_init_done_ = false;
        hook_init_ok_ = false;
        hook_raw_ok_ = false;
        hook_mouse_err_ = 0;
        hook_kbd_err_ = 0;
    }
    hook_stop_ = new std::atomic<bool>(false);
    hook_tid_.store(0);
    hook_thread_ = std::thread(&MainWindow::HookThreadMain, this, hook_stop_, &hook_tid_);

    std::unique_lock<std::mutex> lk(hook_init_mutex_);
    hook_init_cv_.wait_for(lk, std::chrono::seconds(3), [&]() { return hook_init_done_; });
    if (!hook_init_ok_) {
        Logger::Instance().Warn("安装全局键鼠钩子失败 (mouse_err=" + std::to_string(hook_mouse_err_) +
                                 ", kbd_err=" + std::to_string(hook_kbd_err_) + ")，请尝试以管理员身份重新启动。");
    } else {
        if (!hook_raw_ok_) {
            Logger::Instance().Warn("Raw Input 注册失败，已启用边缘推挤兜底检测。");
        }
        Logger::Instance().Info("无界键鼠 v1.2.7（独立模式·独立钩子线程）已启动，正在等待局域网设备连接...");
    }
}

void MainWindow::StopHookThread() {
    if (hook_stop_) hook_stop_->store(true);
    DWORD htid = hook_tid_.load();
    if (htid != 0) PostThreadMessageW(htid, WM_QUIT, 0, 0);
    if (hook_thread_.joinable()) hook_thread_.join();
    delete hook_stop_;
    hook_stop_ = nullptr;
    hook_tid_.store(0);
}

void MainWindow::HookThreadMain(std::atomic<bool>* stop_flag, std::atomic<DWORD>* out_tid) {
    // Isolate WH_MOUSE_LL / WH_KEYBOARD_LL / WM_INPUT from UI stalls (crucial for Win7 300ms LowLevelHooksTimeout).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    out_tid->store(GetCurrentThreadId());

    // Ensure message queue exists before Start/PostThreadMessageW.
    MSG init_msg{};
    PeekMessageW(&init_msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    win::HookCallbacks hcb;
    hcb.is_sharing_enabled = [this]() {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        return cfg_.enable_sharing;
    };
    hcb.is_controlling_remote = [this]() { return engine_.GetFocusMode() == FocusMode::ControllingRemote; };
    hcb.is_controlled_by_remote = [this]() { return engine_.GetFocusMode() == FocusMode::ControlledByRemote; };
    hcb.on_local_edge_cross = [this](Edge edge, double norm_pos) {
        return HandleLocalEdgeCross(edge, norm_pos);
    };
    hcb.on_local_reclaim_from_remote = [this]() {
        ReclaimLocalControlFromRemote();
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
    hcb.on_local_paste_key = [this]() -> bool {
        bool share_files = false;
        {
            std::lock_guard<std::mutex> lk(cfg_mutex_);
            share_files = cfg_.share_files;
        }
        if (!share_files || !clipboard_.IsOfferStillOnClipboard()) return false;
        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_PASTE_TRIGGER, 0, 0);
        return true;
    };

    bool ok = hook_.Start(hinst_, hcb);
    {
        std::lock_guard<std::mutex> lk(hook_init_mutex_);
        hook_init_ok_ = ok;
        hook_raw_ok_ = hook_.IsRawInputRegistered();
        hook_mouse_err_ = hook_.LastMouseHookError();
        hook_kbd_err_ = hook_.LastKbdHookError();
        hook_init_done_ = true;
    }
    hook_init_cv_.notify_all();

    MSG msg{};
    while (!stop_flag->load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    hook_.Stop();
}

void MainWindow::StartNetworkServices() {
    ScreenRect vs = win::GetVirtualScreenRect();
    AppConfig c;
    crypto::Key32 k;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        c = cfg_;
        k = master_key_;
    }

    net::MeshCallbacks mcb;
    mcb.on_peer_connected = [this](const MachineInfo& peer) {
        {
            std::lock_guard<std::mutex> lk(peers_mutex_);
            peer_screens_[peer.id] = peer.virtual_screen;
        }
        auto online_list = GetOnlineIncludingSelf();
        std::vector<uint64_t> known;
        known.reserve(online_list.size());
        for (const auto& op : online_list) {
            known.push_back(op.id);
        }
        bool added = false;
        {
            std::lock_guard<std::mutex> lk(layout_mutex_);
            if (layout_.Version() == 0) {
                layout_.EnsureDeterministicDefaultOrder(known);
            } else {
                added = layout_.EnsureOnlineMachine(peer.id, online_list);
                if (added) {
                    layout_.BumpVersion();
                }
            }
            std::lock_guard<std::mutex> clk(cfg_mutex_);
            cfg_.layout_order = layout_.Order();
            cfg_.layout_version = layout_.Version();
        }
        SaveConfig(config_path_utf8_, cfg_);
        BroadcastLayoutSync(added ? 0 : peer.id);
        Logger::Instance().Info("已连接设备：" + peer.name + " (" + peer.ip + ")");
        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_LAYOUT_CHANGED, 0, 0);
    };
    mcb.on_peer_disconnected = [this](uint64_t peer_id) {
        Logger::Instance().Warn("设备已断开连接。");
        file_receiver_.CleanupPeer(peer_id);
        if (engine_.HandlePeerDisconnected(peer_id)) {
            win::ReleaseAllModifierKeys();
            ScreenRect cur_vs = win::GetVirtualScreenRect();
            Point2D center{cur_vs.left + cur_vs.width / 2, cur_vs.top + cur_vs.height / 2};
            hook_.RequestEndCapture(center);
        }
        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
    };
    mcb.on_auth_failed = [this](const std::string& ip, uint16_t) {
        Logger::Instance().Warn("来自 " + ip + " 的连接安全码校验失败，请确认所有电脑安全码一致！");
    };
    mcb.on_message = [this](uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len) {
        HandleNetworkMessage(peer_id, ch, type, body, len);
    };

    uint16_t bound = 0;
    if (!mesh_.Start(c.machine_id, c.machine_name, c.tcp_port, vs, k, c.manual_peers, mcb, &bound)) {
        Logger::Instance().Error("无法监听 TCP 端口 " + std::to_string(c.tcp_port) + "，请检查端口占用。");
    } else {
        Logger::Instance().Info("TCP 服务已启动，端口：" + std::to_string(bound));
    }

    discovery_.SetInviteCallback([this](const GroupInvitePacket& invite, const std::string& from_ip) {
        std::string cur_key;
        {
            std::lock_guard<std::mutex> lk(cfg_mutex_);
            cur_key = cfg_.security_key;
        }
        if (invite.security_key == cur_key) return;
        auto* inv = new PendingInvite();
        inv->invite_id = invite.invite_id;
        inv->inviter_id = invite.machine_id;
        inv->tcp_port = invite.tcp_port;
        inv->sender_name = invite.sender_name_utf8;
        inv->from_ip = from_ip;
        inv->security_key = invite.security_key;
        if (!hwnd_ || shutting_down_.load() ||
            !PostMessageW(hwnd_, WM_BKVM_GROUP_INVITE, 0, reinterpret_cast<LPARAM>(inv))) {
            delete inv;
        }
    });

    bool disc_ok = discovery_.Start(
        c.machine_id, c.machine_name, c.udp_port, c.tcp_port, vs, k,
        [this](const net::DiscoveredPeer& dp) {
            if (dp.auth_ok && !mesh_.IsPeerConnected(dp.machine_id)) {
                mesh_.ConnectToPeer(dp.ip, dp.tcp_port, dp.machine_id);
            }
        });
    if (!disc_ok) {
        Logger::Instance().Warn("无法绑定 UDP 发现端口 " + std::to_string(c.udp_port) + "，仍可使用手动 IP 连接。");
    }
}

void MainWindow::StopNetworkServices() {
    discovery_.Stop();
    mesh_.Stop();
}

void MainWindow::ReconnectAllAsync() {
    // Auto-apply modified security key (>=4 chars) before rescanning
    wchar_t buf[256] = {};
    GetWindowTextW(edit_sec_key_, buf, 256);
    std::string edited_key = win::WideToUtf8(buf);
    if (edited_key.size() >= 4 && edited_key != cfg_.security_key) {
        if (using_service_.load()) {
            cfg_.security_key = edited_key;
            SaveConfig(config_path_utf8_, cfg_);
            PushConfigToService();
            ipc_.Send(win::IpcType::ReconnectAll, nullptr, 0);
            Logger::Instance().Info("已自动应用修改后的安全码并请求服务重连。");
            return;
        }
        Logger::Instance().Info("检测到安全码已修改，正在后台应用并重连...");
        NetCmd cmd;
        cmd.kind = NetCmdKind::ApplyKey;
        cmd.key = edited_key;
        EnqueueNetCmd(cmd);
        return;
    }

    if (using_service_.load()) {
        ipc_.Send(win::IpcType::ReconnectAll, nullptr, 0);
        Logger::Instance().Info("已通知后台服务重新扫描并重连。");
        return;
    }
    Logger::Instance().Info("正在重新扫描并连接局域网设备...");
    NetCmd cmd;
    cmd.kind = NetCmdKind::Reconnect;
    EnqueueNetCmd(cmd);
}

void MainWindow::ApplySecurityKeyAsync(const std::string& new_key) {
    if (new_key.size() < 4) {
        MessageBoxW(hwnd_, L"\u5B89\u5168\u7801\u957F\u5EA6\u81F3\u5C11\u4E3A 4 \u4E2A\u5B57\u7B26\u3002",
                    win::Utf8ToWide(str::kAppName).c_str(), MB_ICONWARNING | MB_OK);
        return;
    }
    if (using_service_.load()) {
        bool key_changed = false;
        uint64_t self_id = 0;
        {
            std::lock_guard<std::mutex> lk(cfg_mutex_);
            key_changed = (cfg_.security_key != new_key);
            cfg_.security_key = new_key;
            self_id = cfg_.machine_id;
        }
        if (key_changed) {
            {
                std::lock_guard<std::mutex> slk(svc_state_mutex_);
                svc_peers_.clear();
            }
            {
                std::lock_guard<std::mutex> llk(layout_mutex_);
                layout_.SetOrder({self_id});
                layout_.SetVersion(0);
                std::lock_guard<std::mutex> clk(cfg_mutex_);
                cfg_.layout_order = layout_.Order();
                cfg_.layout_version = 0;
            }
            RefreshDevicesUI();
        }
        SaveConfig(config_path_utf8_, cfg_);
        PushConfigToService();
        Logger::Instance().Info("已向后台服务发送新安全码。");
        return;
    }
    NetCmd cmd;
    cmd.kind = NetCmdKind::ApplyKey;
    cmd.key = new_key;
    EnqueueNetCmd(cmd);
}

void MainWindow::SendGroupInviteAction() {
    wchar_t buf[256] = {};
    GetWindowTextW(edit_sec_key_, buf, 256);
    std::string key = win::WideToUtf8(buf);
    if (key.size() < 4) {
        MessageBoxW(hwnd_, L"\u5B89\u5168\u7801\u957F\u5EA6\u81F3\u5C11\u4E3A 4 \u4E2A\u5B57\u7B26\u3002",
                    win::Utf8ToWide(str::kAppName).c_str(), MB_ICONWARNING | MB_OK);
        return;
    }

    std::string cur_key;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        cur_key = cfg_.security_key;
    }
    if (key != cur_key) {
        ApplySecurityKeyAsync(key);
    }

    uint64_t invite_id = crypto::RandomUint64();
    if (invite_id == 0) invite_id = 1;

    if (using_service_.load()) {
        ByteWriter w;
        w.WriteU64(invite_id);
        w.WriteString(key);
        ipc_.Send(win::IpcType::SendGroupInvite, w.Data().data(), w.Data().size());
        Logger::Instance().Info("已请求后台服务发送同组邀请（25 秒内有效），等待局域网其他电脑确认加入...");
    } else {
        NetCmd cmd;
        cmd.kind = NetCmdKind::InviteGroup;
        cmd.invite_id = invite_id;
        cmd.key = key;
        EnqueueNetCmd(cmd);
    }
    tray_.ShowBalloon(str::kAppName, "已发送同组邀请，局域网其他电脑窗口将弹出确认提示。");
}

void MainWindow::HandleIncomingGroupInvite(const PendingInvite& inv) {
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        if (inv.security_key == cfg_.security_key) return;
    }
    {
        std::lock_guard<std::mutex> lk(invite_mutex_);
        if (std::find(seen_invite_ids_.begin(), seen_invite_ids_.end(), inv.invite_id) != seen_invite_ids_.end()) {
            return;
        }
        seen_invite_ids_.push_back(inv.invite_id);
        if (seen_invite_ids_.size() > 128) {
            seen_invite_ids_.erase(seen_invite_ids_.begin());
        }
    }
    if (invite_dialog_open_.exchange(true)) return;

    if (hwnd_) {
        if (!IsWindowVisible(hwnd_)) {
            ShowWindow(hwnd_, SW_SHOWNORMAL);
        }
        SetForegroundWindow(hwnd_);
    }

    std::string sender_label = inv.sender_name.empty() ? "局域网设备" : inv.sender_name;
    std::string prompt =
        "电脑 \"" + sender_label + "\" (" + inv.from_ip + ") 邀请本机加入同一个无界键鼠共享组。\n\n"
        "是否同意加入并自动同步共享安全码？";
    int ans = MessageBoxW(
        hwnd_,
        win::Utf8ToWide(prompt).c_str(),
        L"\u540C\u7EC4\u8054\u673A\u9080\u8BF7", // 同组联机邀请
        MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    invite_dialog_open_.store(false);

    if (ans == IDYES) {
        SetWindowTextW(edit_sec_key_, win::Utf8ToWide(inv.security_key).c_str());
        if (using_service_.load()) {
            uint64_t self_id = 0;
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                cfg_.security_key = inv.security_key;
                self_id = cfg_.machine_id;
            }
            {
                std::lock_guard<std::mutex> slk(svc_state_mutex_);
                svc_peers_.clear();
            }
            {
                std::lock_guard<std::mutex> llk(layout_mutex_);
                layout_.SetOrder({self_id});
                layout_.SetVersion(0);
                std::lock_guard<std::mutex> clk(cfg_mutex_);
                cfg_.layout_order = layout_.Order();
                cfg_.layout_version = 0;
            }
            RefreshDevicesUI();
            SaveConfig(config_path_utf8_, cfg_);
            PushConfigToService();
            ipc_.Send(win::IpcType::ReconnectAll, nullptr, 0);
        } else {
            NetCmd cmd;
            cmd.kind = NetCmdKind::ApplyKey;
            cmd.key = inv.security_key;
            cmd.invite_ip = inv.from_ip;
            cmd.invite_port = inv.tcp_port;
            cmd.invite_peer_id = inv.inviter_id;
            EnqueueNetCmd(cmd);
        }
        Logger::Instance().Info("已接受来自 " + sender_label + " (" + inv.from_ip + ") 的同组邀请，正在自动加入并连接...");
    } else {
        Logger::Instance().Info("已拒绝来自 " + sender_label + " (" + inv.from_ip + ") 的同组邀请。");
    }
}

void MainWindow::KickPeerFromGroup(uint64_t peer_id, const std::string& name) {
    uint64_t self_id = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        self_id = cfg_.machine_id;
    }
    if (peer_id == 0 || peer_id == self_id) return;

    std::string label = name.empty() ? ("设备 " + std::to_string(peer_id % 10000)) : name;
    if (using_service_.load()) {
        {
            std::lock_guard<std::mutex> lk(layout_mutex_);
            layout_.RemoveMachine(peer_id);
        }
        {
            std::lock_guard<std::mutex> slk(svc_state_mutex_);
            svc_peers_.erase(
                std::remove_if(svc_peers_.begin(), svc_peers_.end(),
                               [peer_id](const MachineInfo& m) { return m.id == peer_id; }),
                svc_peers_.end());
        }
        ByteWriter w;
        w.WriteU64(peer_id);
        ipc_.Send(win::IpcType::KickPeerFromGroup, w.Data().data(), w.Data().size());
        RefreshDevicesUI();
        Logger::Instance().Info("已请求将设备 " + label + " 移出当前共享组。");
        return;
    }

    if (engine_.GetFocusMode() == FocusMode::ControllingRemote && engine_.GetTargetId() == peer_id) {
        mesh_.SendControl(peer_id, MsgType::ReleaseAllKeys, nullptr, 0);
        mesh_.SendControl(peer_id, MsgType::FocusLeave, nullptr, 0);
        engine_.ReturnToLocal();
        win::ReleaseAllModifierKeys();
        ScreenRect cur_vs = win::GetVirtualScreenRect();
        Point2D center{cur_vs.left + cur_vs.width / 2, cur_vs.top + cur_vs.height / 2};
        hook_.RequestEndCapture(center);
    } else if (engine_.GetFocusMode() == FocusMode::ControlledByRemote && engine_.GetControllerId() == peer_id) {
        if (engine_.ReturnToLocalIfControlledBy(peer_id)) {
            for (uint16_t vk : engine_.TakePressedRemoteKeys()) {
                win::InjectKeyEvent(vk, 0, true, false);
            }
            win::ReleaseAllModifierKeys();
        }
    }

    bool sent_kick = mesh_.SendControl(peer_id, MsgType::GroupKick, nullptr, 0);
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        if (layout_.RemoveMachine(peer_id)) {
            layout_.BumpVersion();
        }
        std::lock_guard<std::mutex> clk(cfg_mutex_);
        cfg_.layout_order = layout_.Order();
        cfg_.layout_version = layout_.Version();
    }
    SaveConfig(config_path_utf8_, cfg_);

    for (const auto& op : mesh_.GetOnlinePeers()) {
        if (op.id != peer_id) {
            BroadcastLayoutSync(op.id);
        }
    }
    {
        std::lock_guard<std::mutex> plk(peers_mutex_);
        peer_screens_.erase(peer_id);
    }
    discovery_.RemovePeer(peer_id);
    RefreshDevicesUI();
    Logger::Instance().Info("已将设备 " + label + " 移出当前共享组并刷新设备卡片。");

    if (sent_kick) {
        std::thread([this, peer_id]() {
            Sleep(120);
            if (!shutting_down_.load()) {
                mesh_.DisconnectPeer(peer_id);
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_LAYOUT_CHANGED, 0, 0);
            }
        }).detach();
    }
}

void MainWindow::HandleKickedFromGroup(const std::string& new_key) {
    if (new_key.empty()) return;
    if (edit_sec_key_) {
        SetWindowTextW(edit_sec_key_, win::Utf8ToWide(new_key).c_str());
    }
    if (!using_service_.load()) {
        if (engine_.GetFocusMode() == FocusMode::ControllingRemote) {
            engine_.ReturnToLocal();
            win::ReleaseAllModifierKeys();
            ScreenRect cur_vs = win::GetVirtualScreenRect();
            Point2D center{cur_vs.left + cur_vs.width / 2, cur_vs.top + cur_vs.height / 2};
            hook_.RequestEndCapture(center);
        } else if (engine_.GetFocusMode() == FocusMode::ControlledByRemote) {
            engine_.ReturnToLocal();
            for (uint16_t vk : engine_.TakePressedRemoteKeys()) {
                win::InjectKeyEvent(vk, 0, true, false);
            }
            win::ReleaseAllModifierKeys();
        }
    }
    uint64_t self_id = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        self_id = cfg_.machine_id;
        if (!using_service_.load()) {
            // Keep cfg_.security_key unchanged until NetCmd::ApplyKey sees key_changed == true
        } else {
            cfg_.security_key = new_key;
        }
        cfg_.layout_order = {self_id};
        cfg_.layout_version = 0;
    }
    {
        std::lock_guard<std::mutex> llk(layout_mutex_);
        layout_.SetOrder({self_id});
        layout_.SetVersion(0);
    }
    {
        std::lock_guard<std::mutex> plk(peers_mutex_);
        peer_screens_.clear();
    }
    {
        std::lock_guard<std::mutex> slk(svc_state_mutex_);
        svc_peers_.clear();
    }
    if (using_service_.load()) {
        SaveConfig(config_path_utf8_, cfg_);
    } else {
        NetCmd cmd;
        cmd.kind = NetCmdKind::ApplyKey;
        cmd.key = new_key;
        EnqueueNetCmd(cmd);
    }
    RefreshDevicesUI();
    Logger::Instance().Warn("本机已被移出原共享组，已自动更换随机安全码并移除原组设备卡片。");
    tray_.ShowBalloon(str::kAppName, "已被移出原共享组，已自动更换安全码并移除原组设备。");
}

void MainWindow::BroadcastLayoutSync(uint64_t target_peer_id) {
    uint64_t ver = 0;
    LayoutMode mode = LayoutMode::Row1x4;
    std::vector<uint64_t> order;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        ver = layout_.Version();
        mode = layout_.Mode();
        order = layout_.Order();
    }
    if (ver == 0) return;
    ByteWriter w;
    w.WriteU64(ver);
    w.WriteU8(mode == LayoutMode::Grid2x2 ? 1 : 0);
    w.WriteU32(static_cast<uint32_t>(order.size()));
    for (uint64_t id : order) w.WriteU64(id);

    if (target_peer_id != 0) {
        mesh_.SendControl(target_peer_id, MsgType::LayoutSync, w.Data());
    } else {
        mesh_.BroadcastControl(MsgType::LayoutSync, w.Data().data(), w.Data().size());
    }
}

std::vector<MachineInfo> MainWindow::GetOnlineIncludingSelf() {
    auto online = mesh_.GetOnlinePeers();
    MachineInfo self_info;
    self_info.id = cfg_.machine_id;
    self_info.name = cfg_.machine_name;
    self_info.online = true;
    self_info.auth_ok = true;
    self_info.virtual_screen = win::GetVirtualScreenRect();
    online.push_back(self_info);
    return online;
}

void MainWindow::HandleNetworkMessage(uint64_t peer_id, ChannelType, MsgType type, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    switch (type) {
        case MsgType::MachineMetaUpdate: {
            ScreenRect sr;
            std::string name;
            if (r.ReadScreenRect(sr) && r.ReadString(name, 256)) {
                {
                    std::lock_guard<std::mutex> lk(peers_mutex_);
                    peer_screens_[peer_id] = sr;
                }
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
            }
            break;
        }
        case MsgType::LayoutSync: {
            uint64_t ver = 0;
            uint8_t mode_u8 = 0;
            uint32_t cnt = 0;
            if (!r.ReadU64(ver) || !r.ReadU8(mode_u8) || !r.ReadU32(cnt) || cnt > kMaxMachines) break;
            std::vector<uint64_t> ids;
            bool truncated = false;
            for (uint32_t i = 0; i < cnt; ++i) {
                uint64_t id = 0;
                if (!r.ReadU64(id)) {
                    truncated = true;
                    break;
                }
                ids.push_back(id);
            }
            if (truncated) break;
            bool applied = false;
            {
                std::lock_guard<std::mutex> lk(layout_mutex_);
                applied = layout_.ApplyRemoteLayout(ver, mode_u8 == 1 ? LayoutMode::Grid2x2 : LayoutMode::Row1x4, ids);
                if (applied) {
                    std::lock_guard<std::mutex> clk(cfg_mutex_);
                    cfg_.layout_mode = layout_.Mode();
                    cfg_.layout_order = layout_.Order();
                    cfg_.layout_version = layout_.Version();
                }
            }
            if (applied) {
                SaveConfig(config_path_utf8_, cfg_);
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_LAYOUT_CHANGED, 0, 0);
            }
            break;
        }
        case MsgType::LockScreen: {
            win::LockLocalWorkstation();
            break;
        }
        case MsgType::GroupKick: {
            if (engine_.GetFocusMode() == FocusMode::ControllingRemote && engine_.GetTargetId() == peer_id) {
                engine_.ReturnToLocal();
                win::ReleaseAllModifierKeys();
                ScreenRect cur_vs = win::GetVirtualScreenRect();
                Point2D center{cur_vs.left + cur_vs.width / 2, cur_vs.top + cur_vs.height / 2};
                hook_.RequestEndCapture(center);
            } else if (engine_.GetFocusMode() == FocusMode::ControlledByRemote && engine_.GetControllerId() == peer_id) {
                if (engine_.ReturnToLocalIfControlledBy(peer_id)) {
                    for (uint16_t vk : engine_.TakePressedRemoteKeys()) {
                        win::InjectKeyEvent(vk, 0, true, false);
                    }
                    win::ReleaseAllModifierKeys();
                }
            }
            auto* nk = new std::string(crypto::GenerateSecurityKey(16));
            if (!hwnd_ || shutting_down_.load() ||
                !PostMessageW(hwnd_, WM_BKVM_KICKED_FROM_GROUP, 0, reinterpret_cast<LPARAM>(nk))) {
                delete nk;
            }
            break;
        }
        case MsgType::MouseMoveRel: {
            if (!engine_.IsControlledBy(peer_id)) break;
            int32_t dx = 0, dy = 0;
            if (r.ReadI32(dx) && r.ReadI32(dy)) {
                hook_.NotifyRemoteInputActivity();
                ScreenRect local_sr = win::GetVirtualScreenRect();
                // Drop anomalous single-frame warp spikes right after entering ControlledByRemote
                DWORD since_enter = GetTickCount() - enter_focus_tick_.load();
                if (since_enter < 150 &&
                    (std::abs(dx) > local_sr.width / 4 || std::abs(dy) > local_sr.height / 4)) {
                    break;
                }

                uint64_t self_id = 0;
                {
                    std::lock_guard<std::mutex> clk(cfg_mutex_);
                    self_id = cfg_.machine_id;
                }

                // Evaluate edge exit using UNCLAMPED (dx, dy)
                POINT cur{};
                if (GetCursorPos(&cur)) {
                    EdgeCrossing ec = CheckEdgeCrossing(local_sr, cur.x, cur.y, dx, dy);
                    if (ec.edge != Edge::None) {
                        // Suppress accidental immediate bounce-back across the entry edge right after crossing in
                        Edge ent = static_cast<Edge>(entry_edge_.load());
                        if (since_enter < 120 && ec.edge == ent) {
                            break;
                        }
                        std::optional<uint64_t> neighbor;
                        {
                            std::lock_guard<std::mutex> lk(layout_mutex_);
                            neighbor = layout_.FindNeighbor(self_id, ec.edge, GetOnlineIncludingSelf());
                        }
                        if (neighbor.has_value()) {
                            auto fs = EncodeFocusMsg(ec.edge, ec.norm_pos);
                            if (mesh_.SendControl(peer_id, MsgType::FocusSwitch, fs.data(), fs.size())) {
                                engine_.ReturnToLocalIfControlledBy(peer_id);
                                win::ReleaseAllModifierKeys();
                                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
                                break;
                            }
                        }
                    }
                }
                if (!win::InjectMouseMoveRel(dx, dy)) MaybeWarnStandaloneUipiBlock();
            }
            break;
        }
        case MsgType::MouseMoveAbs: {
            if (!engine_.IsControlledBy(peer_id)) break;
            double nx = 0.0, ny = 0.0;
            if (r.ReadF64(nx) && r.ReadF64(ny)) {
                hook_.NotifyRemoteInputActivity();
                ScreenRect vs = win::GetVirtualScreenRect();
                int32_t x = vs.left + static_cast<int32_t>(nx * double(std::max(1, vs.width - 1)));
                int32_t y = vs.top + static_cast<int32_t>(ny * double(std::max(1, vs.height - 1)));
                win::MoveCursorToPointSafe(x, y);
            }
            break;
        }
        case MsgType::MouseButton: {
            if (!engine_.IsControlledBy(peer_id)) break;
            uint8_t btn = 0, down = 0;
            if (r.ReadU8(btn) && r.ReadU8(down)) {
                hook_.NotifyRemoteInputActivity();
                if (!win::InjectMouseButton(static_cast<MouseButtonKind>(btn), down != 0)) {
                    MaybeWarnStandaloneUipiBlock();
                }
            }
            break;
        }
        case MsgType::MouseWheel: {
            if (!engine_.IsControlledBy(peer_id)) break;
            int32_t delta = 0;
            uint8_t horiz = 0;
            if (r.ReadI32(delta) && r.ReadU8(horiz)) {
                hook_.NotifyRemoteInputActivity();
                win::InjectMouseWheel(delta, horiz != 0);
            }
            break;
        }
        case MsgType::KeyEvent: {
            if (!engine_.IsControlledBy(peer_id)) break;
            uint16_t vk = 0, scan = 0;
            uint8_t is_up = 0, is_ext = 0;
            if (r.ReadU16(vk) && r.ReadU16(scan) && r.ReadU8(is_up) && r.ReadU8(is_ext)) {
                hook_.NotifyRemoteInputActivity();
                if (engine_.TrackRemoteKeyAndCheckPaste(peer_id, vk, is_up != 0)) {
                    bool share_files = false;
                    {
                        std::lock_guard<std::mutex> clk(cfg_mutex_);
                        share_files = cfg_.share_files;
                    }
                    if (share_files && clipboard_.IsOfferStillOnClipboard()) {
                        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_PASTE_TRIGGER, 0, 0);
                        break;
                    }
                }
                if (!win::InjectKeyEvent(vk, scan, is_up != 0, is_ext != 0)) {
                    MaybeWarnStandaloneUipiBlock();
                }
            }
            break;
        }
        case MsgType::ReleaseAllKeys: {
            if (engine_.IsControlledBy(peer_id)) {
                win::ReleaseAllModifierKeys();
            }
            break;
        }
        case MsgType::FocusEnter: {
            Edge entry_edge = Edge::Left;
            double norm_pos = 0.5;
            if (DecodeFocusMsg(body, len, entry_edge, norm_pos)) {
                ScreenRect vs = win::GetVirtualScreenRect();
                Point2D pos = MapEntryPosition(vs, entry_edge, norm_pos);
                win::MoveCursorToPointSafe(pos.x, pos.y);
                enter_focus_tick_.store(GetTickCount());
                entry_edge_.store(static_cast<uint8_t>(entry_edge));
                FocusMode prev = engine_.EnterControlledByRemoteEx(peer_id);
                if (prev == FocusMode::ControllingRemote) {
                    // Simultaneous crossing collision: cancel local cursor capture without moving away from entry pos.
                    hook_.RequestCancelCapture();
                }
                hook_.NotifyRemoteFocusEntered();
                bool show_glow = false;
                {
                    std::lock_guard<std::mutex> clk(cfg_mutex_);
                    show_glow = cfg_.show_focus_glow;
                }
                if (hwnd_) {
                    if (show_glow) PostMessageW(hwnd_, WM_BKVM_FOCUS_GLOW, 0, 0);
                    PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
                }
            }
            break;
        }
        case MsgType::FocusLeave: {
            if (engine_.ReturnToLocalIfControlledBy(peer_id)) {
                win::ReleaseAllModifierKeys();
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
            }
            break;
        }
        case MsgType::FocusSwitch: {
            if (!engine_.IsControlling(peer_id)) break;
            Edge exit_edge = Edge::Left;
            double norm_pos = 0.5;
            if (DecodeFocusMsg(body, len, exit_edge, norm_pos)) {
                auto online = GetOnlineIncludingSelf();
                std::optional<uint64_t> next_id;
                {
                    std::lock_guard<std::mutex> lk(layout_mutex_);
                    next_id = layout_.FindNeighbor(peer_id, exit_edge, online);
                }
                ScreenRect vs = win::GetVirtualScreenRect();
                Point2D restore = MapEntryPosition(vs, OppositeEdge(exit_edge), norm_pos);
                if (next_id && *next_id == cfg_.machine_id) {
                    LeaveRemoteControlAndRestore(restore, true);
                } else if (next_id && *next_id != peer_id) {
                    mesh_.SendControl(peer_id, MsgType::ReleaseAllKeys, nullptr, 0);
                    mesh_.SendControl(peer_id, MsgType::FocusLeave, nullptr, 0);
                    engine_.EnterControllingRemote(*next_id);
                    auto fe = EncodeFocusMsg(OppositeEdge(exit_edge), norm_pos);
                    if (!mesh_.SendControl(*next_id, MsgType::FocusEnter, fe.data(), fe.size())) {
                        LeaveRemoteControlAndRestore(restore, false);
                    } else if (hwnd_) {
                        PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
                    }
                } else {
                    LeaveRemoteControlAndRestore(restore, true);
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
        case MsgType::FileClipOffer: {
            if (!cfg_.share_files) break;
            auto* info = new FileClipOfferInfo();
            info->from_id = peer_id;
            uint32_t name_cnt = 0;
            if (r.ReadU64(info->offer_id) && r.ReadU64(info->total_bytes) &&
                r.ReadU32(info->total_files) && r.ReadU32(name_cnt)) {
                for (uint32_t i = 0; i < name_cnt && i < 200; ++i) {
                    std::string rn;
                    if (!r.ReadString(rn, 512)) break;
                    info->root_names.push_back(rn);
                }
                if (!hwnd_ || !PostMessageW(hwnd_, WM_BKVM_FILE_OFFER, 0, reinterpret_cast<LPARAM>(info))) {
                    delete info;
                }
            } else {
                delete info;
            }
            break;
        }
        case MsgType::FileClipClear: {
            clipboard_.ClearPendingOffer();
            break;
        }
        case MsgType::FileClipRequest: {
            bool share_files = false;
            {
                std::lock_guard<std::mutex> clk(cfg_mutex_);
                share_files = cfg_.share_files;
            }
            if (!share_files) {
                ByteWriter cw;
                cw.WriteU64(0);
                mesh_.SendControl(peer_id, MsgType::FileTransferCancel, cw.Data());
                break;
            }
            uint64_t oid = 0;
            if (!r.ReadU64(oid)) break;
            std::vector<std::string> paths;
            {
                std::lock_guard<std::mutex> lk(offer_mutex_);
                if (active_local_offer_id_ == oid) paths = active_local_offer_paths_;
            }
            if (!paths.empty()) {
                Logger::Instance().Info("对方正在粘贴，按需开始发送 " + std::to_string(paths.size()) + " 个文件/目录...");
                StartOutgoingFileTransfer(peer_id, FileTransferMode::ClipPaste, paths);
            } else {
                Logger::Instance().Warn("收到对方的文件拉取请求，但本地文件清单已过期或为空。");
                ByteWriter cw;
                cw.WriteU64(0);
                mesh_.SendControl(peer_id, MsgType::FileTransferCancel, cw.Data());
            }
            break;
        }
        case MsgType::FileTransferStart: {
            ByteReader hr(body, len);
            uint64_t htid = 0;
            uint8_t mode_u8 = 0;
            bool is_clip_paste = (hr.ReadU64(htid) && hr.ReadU8(mode_u8) && mode_u8 == 0);
            std::string dir;
            if (is_clip_paste) {
                dir = win::GetPasteStageDirUtf8();
                CleanupDirectoryContents(dir);
            } else {
                {
                    std::lock_guard<std::mutex> clk(cfg_mutex_);
                    dir = cfg_.receive_dir;
                }
                if (dir.empty()) dir = win::GetDefaultReceiveDirUtf8();
                win::EnsureDirectoryExistsUtf8(dir);
            }
            file_receiver_.HandleStart(peer_id, body, len, dir);
            break;
        }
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
        case MsgType::FileTransferCancel: {
            ByteReader cr(body, len);
            uint64_t tid = 0;
            if (cr.ReadU64(tid) && tid == 0) {
                if (hwnd_) PostMessageW(hwnd_, WM_BKVM_PULL_CANCELED, 0, 0);
            } else {
                file_receiver_.HandleCancel(peer_id, body, len);
            }
            break;
        }
        default:
            break;
    }
}

bool MainWindow::HandleLocalEdgeCross(Edge edge, double norm_pos) {
    auto online = GetOnlineIncludingSelf();
    if (online.size() <= 1) return false;

    uint64_t self_id = 0;
    {
        std::lock_guard<std::mutex> clk(cfg_mutex_);
        self_id = cfg_.machine_id;
    }

    std::optional<uint64_t> target;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        target = layout_.FindNeighbor(self_id, edge, online);
    }
    if (!target) return false;

    if (engine_.GetFocusMode() == FocusMode::ControlledByRemote) {
        uint64_t old_ctrl = engine_.GetControllerId();
        if (old_ctrl != 0 && old_ctrl != *target) {
            mesh_.SendControl(old_ctrl, MsgType::ReleaseAllKeys, nullptr, 0);
            mesh_.SendControl(old_ctrl, MsgType::FocusLeave, nullptr, 0);
        }
        win::ReleaseAllModifierKeys();
    }

    last_exit_edge_ = edge;
    last_exit_norm_ = norm_pos;
    engine_.EnterControllingRemote(*target);

    auto fe = EncodeFocusMsg(OppositeEdge(edge), norm_pos);
    if (!mesh_.SendControl(*target, MsgType::FocusEnter, fe.data(), fe.size())) {
        engine_.ReturnToLocalIfControlling(*target);
        Logger::Instance().Warn("跨屏切换失败：目标设备控制通道不可用。");
        return false;
    }

    if (hwnd_) {
        PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
    }
    return true;
}

void MainWindow::ReclaimLocalControlFromRemote() {
    uint64_t ctrl = engine_.GetControllerId();
    if (ctrl != 0 && engine_.ReturnToLocalIfControlledBy(ctrl)) {
        mesh_.SendControl(ctrl, MsgType::ReleaseAllKeys, nullptr, 0);
        mesh_.SendControl(ctrl, MsgType::FocusLeave, nullptr, 0);
        win::ReleaseAllModifierKeys();
        if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
    }
}

void MainWindow::LeaveRemoteControlAndRestore(const Point2D& restore_pos, bool notify_peer) {
    uint64_t tid = engine_.GetTargetId();
    if (notify_peer && tid != 0) {
        mesh_.SendControl(tid, MsgType::ReleaseAllKeys, nullptr, 0);
        mesh_.SendControl(tid, MsgType::FocusLeave, nullptr, 0);
    }
    engine_.ReturnToLocal();
    win::ReleaseAllModifierKeys();
    hook_.RequestEndCapture(restore_pos);
    if (hwnd_) PostMessageW(hwnd_, WM_BKVM_REFRESH_UI, 0, 0);
}

void MainWindow::HandleEmergencyEscape() {
    ScreenRect vs = win::GetVirtualScreenRect();
    Point2D center{vs.left + vs.width / 2, vs.top + vs.height / 2};
    LeaveRemoteControlAndRestore(center, true);
    Logger::Instance().Info("已通过快捷键 Ctrl+Alt+Home 强制收回本机控制权。");
}

void MainWindow::LockAllMachines() {
    if (using_service_.load()) {
        ipc_.Send(win::IpcType::LockAll, nullptr, 0);
        return;
    }
    mesh_.BroadcastControl(MsgType::LockScreen, nullptr, 0);
    win::LockLocalWorkstation();
}

void MainWindow::OnLocalClipboardText(const std::string& text_utf8) {
    if (!cfg_.share_clipboard_text) return;
    if (engine_.ClipGuard().ShouldIgnore(crypto::Sha256(text_utf8))) return;
    ByteWriter w;
    w.WriteString(text_utf8);
    if (using_service_.load()) {
        ipc_.Send(win::IpcType::ClipTextLocal, w.Data().data(), w.Data().size());
    } else {
        mesh_.BroadcastControl(MsgType::ClipText, w.Data().data(), w.Data().size());
    }
}

void MainWindow::OnLocalClipboardImage(const std::vector<uint8_t>& dib) {
    if (!cfg_.share_clipboard_image) return;
    if (engine_.ClipGuard().ShouldIgnore(crypto::Sha256(dib))) return;
    ByteWriter w;
    w.WriteU32(static_cast<uint32_t>(dib.size()));
    w.WriteBytes(dib.data(), dib.size());
    if (using_service_.load()) {
        ipc_.Send(win::IpcType::ClipImageLocal, w.Data().data(), w.Data().size());
        return;
    }
    auto online = mesh_.GetOnlinePeers();
    for (const auto& p : online) {
        std::vector<uint8_t> payload = w.Data();
        std::thread([this, pid = p.id, payload]() {
            mesh_.SendData(pid, MsgType::ClipImage, payload);
        }).detach();
    }
}

void MainWindow::OnLocalClipboardFiles(const std::vector<std::string>& paths_utf8) {
    if (!cfg_.share_files || paths_utf8.empty()) return;

    // Loopback guard: never re-broadcast files already staged in PasteStage!
    const std::string stage_dir = win::GetPasteStageDirUtf8();
    bool all_in_stage = true;
    for (const auto& p : paths_utf8) {
        if (!IsPathInsideDir(p, stage_dir)) {
            all_in_stage = false;
            break;
        }
    }
    if (all_in_stage) return;

    TransferPlan plan;
    if (!BuildTransferPlan(paths_utf8, plan)) return;

    uint64_t oid = crypto::RandomUint64();
    {
        std::lock_guard<std::mutex> lk(offer_mutex_);
        active_local_offer_id_ = oid;
        active_local_offer_paths_ = paths_utf8;
    }

    if (using_service_.load()) {
        ByteWriter w;
        w.WriteU64(oid);
        w.WriteU64(plan.total_bytes);
        w.WriteU32(plan.total_files);
        w.WriteU32(static_cast<uint32_t>(paths_utf8.size()));
        for (const auto& p : paths_utf8) w.WriteString(p);
        ipc_.Send(win::IpcType::FileClipOfferLocal, w.Data().data(), w.Data().size());
    } else {
        ByteWriter w;
        w.WriteU64(oid);
        w.WriteU64(plan.total_bytes);
        w.WriteU32(plan.total_files);
        w.WriteU32(static_cast<uint32_t>(plan.root_names.size()));
        for (const auto& rn : plan.root_names) w.WriteString(rn);
        mesh_.BroadcastControl(MsgType::FileClipOffer, w.Data().data(), w.Data().size());
    }
    Logger::Instance().Info("已向在线设备通知文件清单（仅粘贴时传输，0 字节预传）：" +
                             std::to_string(plan.total_files) + " 个文件，共 " + FormatSizeZh(plan.total_bytes));
}

void MainWindow::NotifyServiceOfferActive(bool active) {
    if (!using_service_.load()) return;
    ByteWriter w;
    w.WriteU8(active ? 1 : 0);
    ipc_.Send(win::IpcType::SetRemoteOfferActive, w.Data().data(), w.Data().size());
}

bool MainWindow::SendFileClipRequest(uint64_t offer_id, uint64_t peer_id) {
    if (using_service_.load()) {
        ByteWriter w;
        w.WriteU64(offer_id);
        w.WriteU64(peer_id);
        return ipc_.Send(win::IpcType::FileClipRequestPull, w.Data().data(), w.Data().size());
    }
    ByteWriter w;
    w.WriteU64(offer_id);
    return mesh_.SendControl(peer_id, MsgType::FileClipRequest, w.Data());
}

void MainWindow::TriggerOnDemandFilePull() {
    bool share_files = false;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        share_files = cfg_.share_files;
    }
    if (!share_files) return;
    if (!clipboard_.IsOfferStillOnClipboard()) {
        clipboard_.ClearPendingOffer();
        NotifyServiceOfferActive(false);
        return;
    }
    uint64_t offer_id = 0, peer_id = 0, total_bytes = 0;
    if (!clipboard_.GetPendingOffer(offer_id, peer_id, total_bytes)) return;
    if (pull_in_progress_.exchange(true)) {
        DWORD elapsed = GetTickCount() - pull_start_tick_.load();
        if (elapsed < 15000) return;
        Logger::Instance().Warn("上次拉取文件请求超时，正在重新发起请求...");
    }
    pull_start_tick_.store(GetTickCount());
    pull_target_hwnd_ = GetForegroundWindow();
    NotifyServiceOfferActive(false);
    Logger::Instance().Info("检测到粘贴操作，开始按需拉取远端文件（共 " + FormatSizeZh(total_bytes) + "）...");
    if (!SendFileClipRequest(offer_id, peer_id)) {
        pull_in_progress_ = false;
        pull_start_tick_.store(0);
        pull_target_hwnd_ = nullptr;
        NotifyServiceOfferActive(true);
        Logger::Instance().Warn("发送文件拉取请求失败，请检查与源设备的网络连接。");
    }
}

void MainWindow::SendCtrlVToForeground() {
    WORD ctrl_scan = static_cast<WORD>(MapVirtualKeyW(VK_CONTROL, MAPVK_VK_TO_VSC));
    WORD v_scan = static_cast<WORD>(MapVirtualKeyW('V', MAPVK_VK_TO_VSC));
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_CONTROL;
    inputs[0].ki.wScan = ctrl_scan;
    inputs[0].ki.dwExtraInfo = win::kBkvmExtraInfo;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 'V';
    inputs[1].ki.wScan = v_scan;
    inputs[1].ki.dwExtraInfo = win::kBkvmExtraInfo;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = 'V';
    inputs[2].ki.wScan = v_scan;
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[2].ki.dwExtraInfo = win::kBkvmExtraInfo;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_CONTROL;
    inputs[3].ki.wScan = ctrl_scan;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].ki.dwExtraInfo = win::kBkvmExtraInfo;
    if (SendInput(4, inputs, sizeof(INPUT)) != 4) {
        Logger::Instance().Warn("自动注入 Ctrl+V 失败，请手动再按一次 Ctrl+V 粘贴文件。");
    }
}

void MainWindow::StartOutgoingFileTransfer(uint64_t peer_id, FileTransferMode mode, const std::vector<std::string>& paths_utf8) {
    if (paths_utf8.empty()) return;
    if (using_service_.load()) {
        ByteWriter w;
        w.WriteU64(peer_id);
        w.WriteU8(static_cast<uint8_t>(mode));
        w.WriteU32(static_cast<uint32_t>(paths_utf8.size()));
        for (const auto& p : paths_utf8) w.WriteString(p);
        ipc_.Send(win::IpcType::SendFilesToPeer, w.Data().data(), w.Data().size());
        return;
    }
    uint64_t tid = next_transfer_id_.fetch_add(1);
    std::lock_guard<std::mutex> lock(send_threads_mutex_);
    send_threads_.emplace_back([this, tid, peer_id, mode, paths_utf8]() {
        bool ok = file_sender_.SendFiles(
            tid, peer_id, mode, paths_utf8,
            [this, peer_id](MsgType type, const uint8_t* body, size_t len) {
                return mesh_.SendData(peer_id, type, body, len);
            },
            [this](const FileTransferProgress& prog) {
                OnTransferProgressAsync(prog);
            });
        if (!ok && mode == FileTransferMode::ClipPaste) {
            ByteWriter cw;
            cw.WriteU64(0);
            mesh_.SendControl(peer_id, MsgType::FileTransferCancel, cw.Data());
        }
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

void MainWindow::CheckNetworkChange() {
    if (using_service_.load()) return;
    auto ips = net::GetLocalIPv4Addresses();
    std::string key = JoinIps(ips);
    if (key != last_ips_key_) {
        last_ips_key_ = key;
        Logger::Instance().Info("检测到本地 IP 变化 (" + key + ")，正在自动重新广播并重连...");
        NetCmd cmd;
        cmd.kind = NetCmdKind::Reconnect;
        EnqueueNetCmd(cmd);
    }
}

void MainWindow::RefreshDevicesUI() {
    std::vector<MachineInfo> online_peers;
    std::vector<net::DiscoveredPeer> discovered;
    std::string local_ips;
    bool auth_mismatch = false;
    FocusMode fmode = FocusMode::Local;
    uint64_t target_id = 0;

    if (using_service_.load()) {
        std::lock_guard<std::mutex> lk(svc_state_mutex_);
        for (const auto& p : svc_peers_) {
            if (p.online && p.auth_ok) {
                online_peers.push_back(p);
            } else if (!p.auth_ok) {
                net::DiscoveredPeer dp;
                dp.machine_id = p.id;
                dp.name = p.name;
                dp.ip = p.ip;
                dp.tcp_port = p.port;
                dp.auth_ok = false;
                discovered.push_back(dp);
            }
        }
        local_ips = svc_local_ips_.empty() ? JoinIps(net::GetLocalIPv4Addresses()) : svc_local_ips_;
        auth_mismatch = svc_auth_mismatch_;
        fmode = svc_focus_mode_;
        target_id = svc_target_id_;
    } else {
        online_peers = mesh_.GetOnlinePeers();
        discovered = discovery_.GetDiscoveredPeers();
        local_ips = JoinIps(net::GetLocalIPv4Addresses());
        fmode = engine_.GetFocusMode();
        target_id = engine_.GetTargetId();
    }

    // Local info header
    std::string mode_tag = using_service_.load() ? "  [服务模式]" : "  [独立模式]";
    std::string info = std::string(str::kLocalMachine) + cfg_.machine_name + "  |  IP: " + local_ips + mode_tag;
    SetWindowTextW(lbl_local_info_, win::Utf8ToWide(info).c_str());

    // Build layout slots
    std::vector<MachineInfo> slots;
    std::vector<uint64_t> ids;
    LayoutMode lmode = LayoutMode::Row1x4;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        lmode = layout_.Mode();
        ids = layout_.BuildSlots(kMaxMachines);
    }
    for (uint64_t id : ids) {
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

    uint64_t active_id = (fmode == FocusMode::ControllingRemote) ? target_id : cfg_.machine_id;
    layout_canvas_.SetData(lmode, cfg_.machine_id, slots, active_id);

    // Discovered / connected listbox
    SendMessageW(list_devices_, LB_RESETCONTENT, 0, 0);
    for (const auto& p : online_peers) {
        std::string line = "[已连接] " + p.name + "  (" + p.ip + ":" + std::to_string(p.port) + ")";
        SendMessageW(list_devices_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(line).c_str()));
    }
    for (const auto& dp : discovered) {
        if (!using_service_.load() && mesh_.IsPeerConnected(dp.machine_id)) continue;
        std::string status = dp.auth_ok ? "[发现·连接中] " : str::kKeyMismatchHint;
        std::string line = status + dp.name + "  (" + dp.ip + ":" + std::to_string(dp.tcp_port) + ")";
        SendMessageW(list_devices_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(line).c_str()));
    }
    if (online_peers.empty() && discovered.empty()) {
        std::string line = auth_mismatch
            ? "检测到认证失败：请核对所有电脑的共享安全码是否完全一致。"
            : "暂未发现其他设备，请确认所有电脑运行本软件且在同一局域网。";
        SendMessageW(list_devices_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(win::Utf8ToWide(line).c_str()));
    }

    std::vector<win::ContextMenuPeer> menu_peers;
    menu_peers.reserve(online_peers.size());
    for (const auto& p : online_peers) {
        menu_peers.push_back({p.id, p.name});
    }
    win::SyncExplorerContextMenu(menu_peers);

    UpdateTrayTooltipAndIcon();
}

void MainWindow::UpdateTrayTooltipAndIcon() {
    size_t peer_count = 0;
    FocusMode fmode = FocusMode::Local;
    if (using_service_.load()) {
        std::lock_guard<std::mutex> lk(svc_state_mutex_);
        for (const auto& p : svc_peers_) {
            if (p.online && p.auth_ok) ++peer_count;
        }
        fmode = svc_focus_mode_;
    } else {
        peer_count = mesh_.GetOnlinePeers().size();
        fmode = engine_.GetFocusMode();
    }

    TrayState ts = TrayState::Normal;
    std::string state_txt = "已连接 " + std::to_string(peer_count) + " 台设备";
    if (!cfg_.enable_sharing) {
        ts = TrayState::Paused;
        state_txt = "已暂停";
    } else if (fmode == FocusMode::ControllingRemote) {
        ts = TrayState::ControllingRemote;
        state_txt = "正在控制远程电脑";
    } else if (fmode == FocusMode::ControlledByRemote) {
        ts = TrayState::ControlledByRemote;
        state_txt = "正在被远程控制";
    }
    tray_.SetState(ts);
    tray_.UpdateTooltip("无界键鼠 - " + state_txt);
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
    bi.lpszTitle = L"\u9009\u62E9\u8DE8\u673A\u6587\u4EF6\u4F20\u8F93\u76EE\u5F55";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH] = {};
        if (SHGetPathFromIDListW(pidl, path)) {
            std::string new_dir = win::WideToUtf8(path);
            win::EnsureDirectoryExistsUtf8(new_dir);
            win::CreateDesktopShortcutToDir(new_dir, true);
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                cfg_.receive_dir = new_dir;
            }
            SetWindowTextW(edit_recv_dir_, path);
            SaveConfig(config_path_utf8_, cfg_);
            if (using_service_.load()) PushConfigToService();
        }
        CoTaskMemFree(pidl);
    }
}

void MainWindow::SaveAndSyncConfig() {
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        cfg_.enable_sharing = (SendMessageW(chk_enable_sharing_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        cfg_.share_clipboard_text = (SendMessageW(chk_clip_text_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        cfg_.share_clipboard_image = (SendMessageW(chk_clip_image_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        cfg_.share_files = (SendMessageW(chk_clip_files_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        cfg_.show_focus_glow = (SendMessageW(chk_focus_glow_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    }
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        cfg_.layout_order = layout_.Order();
        cfg_.layout_version = layout_.Version();
    }
    SaveConfig(config_path_utf8_, cfg_);
    if (using_service_.load()) PushConfigToService();
    UpdateTrayTooltipAndIcon();
}

void MainWindow::StartProbeAsync(const std::string& spec) {
    std::string host;
    uint16_t port = cfg_.tcp_port;
    if (!net::ParseHostPort(spec, cfg_.tcp_port, host, port)) {
        MessageBoxW(hwnd_, L"\u8BF7\u8F93\u5165\u6709\u6548\u7684 IP \u6216\u4E3B\u673A\u540D\uFF08\u53EF\u9644\u5E26 :port\uFF09\u3002",
                    win::Utf8ToWide(str::kAppName).c_str(), MB_ICONWARNING | MB_OK);
        return;
    }
    Logger::Instance().Info("正在测试连通性: " + host + ":" + std::to_string(port) + " ...");
    std::thread([this, host, port]() {
        auto res = net::ProbeTcpEndpoint(host, port, 2500);
        auto* copy = new net::TcpProbeResult(res);
        if (!hwnd_ || shutting_down_.load() ||
            !PostMessageW(hwnd_, WM_BKVM_PROBE_RESULT, 0, reinterpret_cast<LPARAM>(copy))) {
            delete copy;
        }
    }).detach();
}

void MainWindow::OnCommand(int id, int code, HWND) {
    switch (id) {
        case ID_BTN_SAVE_ALIAS: {
            wchar_t buf[128] = {};
            GetWindowTextW(edit_alias_, buf, 128);
            std::string alias = win::WideToUtf8(buf);
            if (alias.empty()) alias = win::GetLocalComputerNameUtf8();
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                cfg_.machine_name = alias;
            }
            SaveConfig(config_path_utf8_, cfg_);
            if (using_service_.load()) {
                PushConfigToService();
            } else {
                discovery_.UpdateLocalName(alias);
                mesh_.UpdateLocalName(alias);
            }
            Logger::Instance().Info("本机别名已更新并广播：" + alias);
            RefreshDevicesUI();
            break;
        }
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
            ApplySecurityKeyAsync(win::WideToUtf8(buf));
            break;
        }
        case ID_BTN_INVITE_GROUP:
            SendGroupInviteAction();
            break;
        case ID_RADIO_ROW:
            {
                std::lock_guard<std::mutex> lk(layout_mutex_);
                cfg_.layout_mode = LayoutMode::Row1x4;
                layout_.SetMode(cfg_.layout_mode);
                layout_.BumpVersion();
                cfg_.layout_version = layout_.Version();
            }
            SaveConfig(config_path_utf8_, cfg_);
            if (using_service_.load()) PushConfigToService();
            else BroadcastLayoutSync(0);
            RefreshDevicesUI();
            break;
        case ID_RADIO_GRID:
            {
                std::lock_guard<std::mutex> lk(layout_mutex_);
                cfg_.layout_mode = LayoutMode::Grid2x2;
                layout_.SetMode(cfg_.layout_mode);
                layout_.BumpVersion();
                cfg_.layout_version = layout_.Version();
            }
            SaveConfig(config_path_utf8_, cfg_);
            if (using_service_.load()) PushConfigToService();
            else BroadcastLayoutSync(0);
            RefreshDevicesUI();
            break;
        case ID_BTN_RESCAN:
            ReconnectAllAsync();
            break;

        case ID_CHK_ENABLE_SHARING:
        case ID_CHK_CLIP_TEXT:
        case ID_CHK_CLIP_IMAGE:
        case ID_CHK_CLIP_FILES:
        case ID_CHK_FOCUS_GLOW:
            SaveAndSyncConfig();
            break;
        case ID_BTN_BROWSE_RECV:
            BrowseReceiveDir();
            break;
        case ID_BTN_OPEN_RECV:
            win::OpenFolderInExplorer(cfg_.receive_dir);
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
        case ID_BTN_SVC_INSTALL:
            if (!using_service_.load()) {
                StopHookThread();
                StopNetworkServices();
                StopNetCtrlThread();
            }
            if (win::RunServiceControlElevated(L"--install-service")) {
                Logger::Instance().Info("已安装并启动系统后台服务。");
                if (!using_service_.load() && TryAttachService()) {
                    PushConfigToService();
                } else if (!using_service_.load()) {
                    StartNetCtrlThread();
                    StartNetworkServices();
                    StartHookThread();
                }
            } else if (!using_service_.load()) {
                StartNetCtrlThread();
                StartNetworkServices();
                StartHookThread();
            }
            RefreshServiceStatusUI();
            RefreshDevicesUI();
            break;
        case ID_BTN_SVC_START:
            if (!using_service_.load()) {
                StopHookThread();
                StopNetworkServices();
                StopNetCtrlThread();
            }
            win::RunServiceControlElevated(L"--start-service");
            if (!using_service_.load() && TryAttachService()) {
                PushConfigToService();
            } else if (!using_service_.load()) {
                StartNetCtrlThread();
                StartNetworkServices();
                StartHookThread();
            }
            RefreshServiceStatusUI();
            RefreshDevicesUI();
            break;
        case ID_BTN_SVC_STOP:
            ipc_.Disconnect();
            using_service_ = false;
            win::RunServiceControlElevated(L"--stop-service");
            StartNetCtrlThread();
            StartNetworkServices();
            StartHookThread();
            RefreshServiceStatusUI();
            RefreshDevicesUI();
            break;
        case ID_BTN_SVC_UNINSTALL:
            ipc_.Disconnect();
            using_service_ = false;
            win::RunServiceControlElevated(L"--uninstall-service");
            StartNetCtrlThread();
            StartNetworkServices();
            StartHookThread();
            RefreshServiceStatusUI();
            RefreshDevicesUI();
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
            if (using_service_.load()) {
                cfg_.udp_port = static_cast<uint16_t>(up);
                cfg_.tcp_port = static_cast<uint16_t>(tp);
                SaveConfig(config_path_utf8_, cfg_);
                PushConfigToService();
            } else {
                NetCmd cmd;
                cmd.kind = NetCmdKind::SavePorts;
                cmd.udp_port = static_cast<uint16_t>(up);
                cmd.tcp_port = static_cast<uint16_t>(tp);
                EnqueueNetCmd(cmd);
            }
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
        case ID_LIST_MANUAL: {
            if (code == LBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessageW(list_manual_, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(cfg_.manual_peers.size())) {
                    SetWindowTextW(edit_manual_ip_, win::Utf8ToWide(cfg_.manual_peers[sel]).c_str());
                }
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
                    if (using_service_.load()) {
                        PushConfigToService();
                    } else {
                        mesh_.UpdateManualPeers(cfg_.manual_peers);
                        mesh_.ConnectToPeer(host, port, 0);
                    }
                }
            }
            break;
        }
        case ID_BTN_UPDATE_MANUAL: {
            int sel = static_cast<int>(SendMessageW(list_manual_, LB_GETCURSEL, 0, 0));
            if (sel < 0 || sel >= static_cast<int>(cfg_.manual_peers.size())) break;
            wchar_t buf[256] = {};
            GetWindowTextW(edit_manual_ip_, buf, 256);
            std::string host;
            uint16_t port = cfg_.tcp_port;
            if (net::ParseHostPort(win::WideToUtf8(buf), cfg_.tcp_port, host, port)) {
                std::string norm = host + ":" + std::to_string(port);
                cfg_.manual_peers[sel] = norm;
                SendMessageW(list_manual_, LB_DELETESTRING, sel, 0);
                SendMessageW(list_manual_, LB_INSERTSTRING, sel, reinterpret_cast<LPARAM>(win::Utf8ToWide(norm).c_str()));
                SendMessageW(list_manual_, LB_SETCURSEL, sel, 0);
                SaveConfig(config_path_utf8_, cfg_);
                if (using_service_.load()) {
                    PushConfigToService();
                } else {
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
                if (using_service_.load()) PushConfigToService();
                else mesh_.UpdateManualPeers(cfg_.manual_peers);
            }
            break;
        }
        case ID_BTN_PROBE_MANUAL: {
            wchar_t buf[256] = {};
            GetWindowTextW(edit_manual_ip_, buf, 256);
            std::string spec = win::WideToUtf8(buf);
            if (spec.empty()) {
                int sel = static_cast<int>(SendMessageW(list_manual_, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(cfg_.manual_peers.size())) {
                    spec = cfg_.manual_peers[sel];
                }
            }
            if (!spec.empty()) StartProbeAsync(spec);
            break;
        }

        case ID_BTN_CLEAR_LOG:
            Logger::Instance().Clear();
            SetWindowTextW(edit_log_, L"");
            if (using_service_.load()) ipc_.Send(win::IpcType::ClearLogs, nullptr, 0);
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
            SaveAndSyncConfig();
            if (!cfg_.enable_sharing && engine_.GetFocusMode() == FocusMode::ControllingRemote) {
                HandleEmergencyEscape();
            }
            Logger::Instance().Info(cfg_.enable_sharing ? "已恢复跨屏共享。" : "已暂停跨屏共享。");
            break;
        case IDM_TRAY_LOCK_ALL:
            LockAllMachines();
            break;
        case IDM_TRAY_PASTE_REMOTE:
            TriggerOnDemandFilePull();
            break;
        case IDM_TRAY_RECONNECT:
            ReconnectAllAsync();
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
        case WM_COPYDATA: {
            auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (cds && cds->dwData == kCopyDataSendToPeer && cds->lpData && cds->cbData > 8) {
                ByteReader r(static_cast<const uint8_t*>(cds->lpData), cds->cbData);
                uint64_t peer_id = 0;
                std::string path_utf8;
                if (r.ReadU64(peer_id) && r.ReadString(path_utf8, 4096) && peer_id != 0 && !path_utf8.empty()) {
                    auto& vec = pending_send_batches_[peer_id];
                    if (std::find(vec.begin(), vec.end(), path_utf8) == vec.end()) {
                        vec.push_back(std::move(path_utf8));
                    }
                    SetTimer(hwnd_, kTimerSendBatch, 180, nullptr);
                    return TRUE;
                }
            }
            return FALSE;
        }
        case WM_COMMAND:
            OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
            return 0;
        case WM_TIMER:
            if (wParam == kTimerRefresh) {
                CheckNetworkChange();
                RefreshDevicesUI();
            } else if (wParam == kTimerSendBatch) {
                KillTimer(hwnd_, kTimerSendBatch);
                std::unordered_map<uint64_t, std::vector<std::string>> batches;
                batches.swap(pending_send_batches_);
                for (const auto& kv : batches) {
                    if (!kv.second.empty()) {
                        Logger::Instance().Info("右键菜单发起传送 " + std::to_string(kv.second.size()) + " 个文件/目录...");
                        StartOutgoingFileTransfer(kv.first, FileTransferMode::DragDrop, kv.second);
                    }
                }
            }
            return 0;
        case WM_DISPLAYCHANGE: {
            if (!using_service_.load()) {
                ScreenRect vs = win::GetVirtualScreenRect();
                discovery_.UpdateLocalScreen(vs);
                mesh_.UpdateLocalScreen(vs);
            }
            return 0;
        }
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                DWORD now = GetTickCount();
                if (now - last_resume_tick_ > 2000) {
                    last_resume_tick_ = now;
                    Logger::Instance().Info("检测到系统从休眠恢复，正在重新广播并重连...");
                    ReconnectAllAsync();
                }
            }
            return TRUE;
        case WM_CLOSE:
            if (!shutting_down_.load()) {
                ShowWindow(hwnd_, SW_HIDE);
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd_, kTimerRefresh);
            KillTimer(hwnd_, kTimerSendBatch);
            win::ClearExplorerContextMenu();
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
        case WM_BKVM_LAYOUT_CHANGED:
            SendMessageW(radio_row_, BM_SETCHECK, cfg_.layout_mode == LayoutMode::Row1x4 ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(radio_grid_, BM_SETCHECK, cfg_.layout_mode == LayoutMode::Grid2x2 ? BST_CHECKED : BST_UNCHECKED, 0);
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
                if (p->mode == FileTransferMode::ClipPaste) {
                    bool was_pull = pull_in_progress_.exchange(false);
                    pull_start_tick_.store(0);
                    HWND target_hw = pull_target_hwnd_;
                    pull_target_hwnd_ = nullptr;

                    if (p->finished && !p->output_paths.empty()) {
                        clipboard_.SetFilesUtf8(p->output_paths, true);
                        NotifyServiceOfferActive(false);
                        if (was_pull && target_hw && GetForegroundWindow() == target_hw) {
                            SendCtrlVToForeground();
                            Logger::Instance().Info("远端文件拉取完成，已自动粘贴。");
                        } else {
                            tray_.ShowBalloon(str::kAppName, "远端文件已就绪，请按 Ctrl+V 粘贴。");
                            Logger::Instance().Info("远端文件已就绪，可按 Ctrl+V 粘贴。");
                        }
                    } else if (was_pull) {
                        NotifyServiceOfferActive(true);
                        Logger::Instance().Warn("拉取远端文件失败或已取消。");
                    }
                } else if (p->finished && !p->output_paths.empty()) {
                    std::string msg_zh = "已接收 " + std::to_string(p->files_done) + " 个文件，已保存至：" + p->target_dir;
                    tray_.ShowBalloon(str::kAppName, msg_zh);
                    Logger::Instance().Info(msg_zh);
                }
                delete p;
            }
            return 0;
        }
        case WM_BKVM_FILE_OFFER: {
            auto* info = reinterpret_cast<FileClipOfferInfo*>(lParam);
            if (info) {
                if (cfg_.share_files) {
                    CleanupDirectoryContents(win::GetPasteStageDirUtf8());
                    pull_in_progress_ = false;
                    pull_start_tick_.store(0);
                    clipboard_.SetPrivateFileOffer(info->offer_id, info->from_id, info->total_bytes);
                    NotifyServiceOfferActive(true);
                    std::string desc = "远端已复制 " + std::to_string(info->total_files) +
                                       " 个文件（" + FormatSizeZh(info->total_bytes) + "），按 Ctrl+V 粘贴时开始传输。";
                    Logger::Instance().Info(desc);
                    tray_.ShowBalloon(str::kAppName, desc);
                }
                delete info;
            }
            return 0;
        }
        case WM_BKVM_PASTE_TRIGGER:
            TriggerOnDemandFilePull();
            return 0;
        case WM_BKVM_PULL_CANCELED:
            pull_in_progress_ = false;
            pull_start_tick_.store(0);
            pull_target_hwnd_ = nullptr;
            NotifyServiceOfferActive(true);
            Logger::Instance().Warn("远端文件复制清单已失效或传输被取消，请重新在对方电脑按 Ctrl+C 复制文件。");
            return 0;
        case WM_BKVM_FOCUS_GLOW:
            if (cfg_.show_focus_glow) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenRect target_sr = win::GetVirtualScreenRect();
                HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
                if (mon) {
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(mon, &mi)) {
                        target_sr.left = mi.rcMonitor.left;
                        target_sr.top = mi.rcMonitor.top;
                        target_sr.width = mi.rcMonitor.right - mi.rcMonitor.left;
                        target_sr.height = mi.rcMonitor.bottom - mi.rcMonitor.top;
                    }
                }
                focus_overlay_.Flash(target_sr, 1000);
            }
            return 0;
        case WM_BKVM_CURSOR_BEGIN:
            hook_.RequestBeginCapture();
            return 0;
        case WM_BKVM_CURSOR_END: {
            auto* pt = reinterpret_cast<Point2D*>(lParam);
            ScreenRect vs = win::GetVirtualScreenRect();
            Point2D restore = pt ? *pt : Point2D{vs.left + vs.width / 2, vs.top + vs.height / 2};
            delete pt;
            hook_.RequestEndCapture(restore);
            return 0;
        }
        case WM_BKVM_CLIP_APPLY:
            ApplyPendingClipboard();
            return 0;
        case WM_BKVM_IPC_SNAPSHOT: {
            auto* vec = reinterpret_cast<std::vector<uint8_t>*>(lParam);
            if (vec) {
                ApplyServiceSnapshot(*vec);
                delete vec;
            }
            return 0;
        }
        case WM_BKVM_IPC_DISCONNECT:
            using_service_ = false;
            Logger::Instance().Warn("与后台服务的连接已断开。");
            RefreshServiceStatusUI();
            RefreshDevicesUI();
            return 0;
        case WM_BKVM_PROBE_RESULT: {
            auto* res = reinterpret_cast<net::TcpProbeResult*>(lParam);
            if (res) {
                Logger::Instance().Info(std::string("连通性测试结果：") + res->detail_zh);
                MessageBoxW(hwnd_, win::Utf8ToWide(res->detail_zh).c_str(),
                            win::Utf8ToWide(str::kAppName).c_str(),
                            (res->ok ? MB_ICONINFORMATION : MB_ICONWARNING) | MB_OK);
                delete res;
            }
            return 0;
        }
        case WM_BKVM_GROUP_INVITE: {
            auto* inv = reinterpret_cast<PendingInvite*>(lParam);
            if (inv) {
                HandleIncomingGroupInvite(*inv);
                delete inv;
            }
            return 0;
        }
        case WM_BKVM_KICKED_FROM_GROUP: {
            auto* nk = reinterpret_cast<std::string*>(lParam);
            if (nk) {
                HandleKickedFromGroup(*nk);
                delete nk;
            }
            return 0;
        }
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
