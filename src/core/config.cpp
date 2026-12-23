#include "core/config.h"
#include "core/crypto.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace bkvm {

namespace {

#ifdef _WIN32
std::wstring ToWide(const std::string& u8) {
    if (u8.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), &w[0], n);
    return w;
}
#endif

std::string Trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t p = s.find(sep, start);
        if (p == std::string::npos) {
            std::string part = Trim(s.substr(start));
            if (!part.empty()) out.push_back(part);
            break;
        }
        std::string part = Trim(s.substr(start, p - start));
        if (!part.empty()) out.push_back(part);
        start = p + 1;
    }
    return out;
}

bool ParseBool(const std::string& v, bool def) {
    std::string l = v;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (l == "1" || l == "true" || l == "yes") return true;
    if (l == "0" || l == "false" || l == "no") return false;
    return def;
}

void EnsureParentDir(const std::string& path_utf8) {
    size_t pos = path_utf8.find_last_of("/\\");
    if (pos == std::string::npos) return;
    std::string dir = path_utf8.substr(0, pos);
    if (dir.empty()) return;
#ifdef _WIN32
    std::wstring wdir = ToWide(dir);
    for (size_t i = 0; i <= wdir.size(); ++i) {
        if (i == wdir.size() || wdir[i] == L'\\' || wdir[i] == L'/') {
            if (i > 2) {
                std::wstring sub = wdir.substr(0, i);
                CreateDirectoryW(sub.c_str(), nullptr);
            }
        }
    }
#else
    for (size_t i = 1; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == '/') {
            std::string sub = dir.substr(0, i);
            mkdir(sub.c_str(), 0755);
        }
    }
#endif
}

FILE* OpenFileUtf8(const std::string& path_utf8, const char* mode) {
#ifdef _WIN32
    std::wstring wp = ToWide(path_utf8);
    std::wstring wm;
    for (const char* p = mode; *p; ++p) wm.push_back(static_cast<wchar_t>(*p));
    return _wfopen(wp.c_str(), wm.c_str());
#else
    return std::fopen(path_utf8.c_str(), mode);
#endif
}

} // namespace

void EnsureConfigDefaults(AppConfig& cfg, const std::string& default_machine_name) {
    if (cfg.machine_id == 0) cfg.machine_id = crypto::RandomUint64();
    if (cfg.machine_name.empty()) cfg.machine_name = default_machine_name.empty() ? "Windows-PC" : default_machine_name;
    if (cfg.security_key.size() < 4) cfg.security_key = crypto::GenerateSecurityKey(16);
    if (cfg.udp_port == 0) cfg.udp_port = kDefaultUdpPort;
    if (cfg.tcp_port == 0) cfg.tcp_port = kDefaultTcpPort;
    if (cfg.corner_deadzone_px < 0) cfg.corner_deadzone_px = 0;
    if (cfg.corner_deadzone_px > 200) cfg.corner_deadzone_px = 200;
    if (cfg.mouse_sensitivity_pct < 50) cfg.mouse_sensitivity_pct = 50;
    if (cfg.mouse_sensitivity_pct > 200) cfg.mouse_sensitivity_pct = 200;
    if (std::find(cfg.layout_order.begin(), cfg.layout_order.end(), cfg.machine_id) == cfg.layout_order.end()) {
        cfg.layout_order.insert(cfg.layout_order.begin(), cfg.machine_id);
    }
    if (cfg.layout_order.size() > kMaxMachines) {
        cfg.layout_order.resize(kMaxMachines);
    }
}

bool LoadConfig(const std::string& path_utf8, AppConfig& cfg) {
    FILE* f = OpenFileUtf8(path_utf8, "rb");
    if (!f) return false;

    std::string content;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        content.append(buf, n);
    }
    std::fclose(f);

    // Strip UTF-8 BOM if present
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }

    std::istringstream iss(content);
    std::string line;
    while (std::getline(iss, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = Trim(line.substr(0, eq));
        std::string val = Trim(line.substr(eq + 1));

        if (key == "machine_id") {
            try { cfg.machine_id = std::stoull(val); } catch (...) {}
        } else if (key == "machine_name") {
            cfg.machine_name = val;
        } else if (key == "security_key") {
            cfg.security_key = val;
        } else if (key == "udp_port") {
            try { int p = std::stoi(val); if (p > 0 && p < 65536) cfg.udp_port = uint16_t(p); } catch (...) {}
        } else if (key == "tcp_port") {
            try { int p = std::stoi(val); if (p > 0 && p < 65536) cfg.tcp_port = uint16_t(p); } catch (...) {}
        } else if (key == "layout_mode") {
            cfg.layout_mode = (val == "grid2x2" || val == "1") ? LayoutMode::Grid2x2 : LayoutMode::Row1x4;
        } else if (key == "layout_order") {
            cfg.layout_order.clear();
            for (const auto& part : Split(val, ',')) {
                try {
                    uint64_t id = std::stoull(part);
                    if (id != 0 && cfg.layout_order.size() < kMaxMachines) cfg.layout_order.push_back(id);
                } catch (...) {}
            }
        } else if (key == "manual_peers") {
            cfg.manual_peers = Split(val, ',');
        } else if (key == "enable_sharing") {
            cfg.enable_sharing = ParseBool(val, cfg.enable_sharing);
        } else if (key == "avoid_corners") {
            cfg.avoid_corners = ParseBool(val, cfg.avoid_corners);
        } else if (key == "corner_deadzone_px") {
            try { cfg.corner_deadzone_px = std::stoi(val); } catch (...) {}
        } else if (key == "share_clipboard_text") {
            cfg.share_clipboard_text = ParseBool(val, cfg.share_clipboard_text);
        } else if (key == "share_clipboard_image") {
            cfg.share_clipboard_image = ParseBool(val, cfg.share_clipboard_image);
        } else if (key == "share_files") {
            cfg.share_files = ParseBool(val, cfg.share_files);
        } else if (key == "enable_edge_drag_drop") {
            cfg.enable_edge_drag_drop = ParseBool(val, cfg.enable_edge_drag_drop);
        } else if (key == "receive_dir") {
            cfg.receive_dir = val;
        } else if (key == "start_minimized") {
            cfg.start_minimized = ParseBool(val, cfg.start_minimized);
        } else if (key == "auto_start") {
            cfg.auto_start = ParseBool(val, cfg.auto_start);
        } else if (key == "layout_version") {
            try { cfg.layout_version = std::stoull(val); } catch (...) {}
        } else if (key == "enable_hotkeys") {
            cfg.enable_hotkeys = ParseBool(val, cfg.enable_hotkeys);
        } else if (key == "show_focus_glow") {
            cfg.show_focus_glow = ParseBool(val, cfg.show_focus_glow);
        } else if (key == "auto_mouse_sensitivity") {
            cfg.auto_mouse_sensitivity = ParseBool(val, cfg.auto_mouse_sensitivity);
        } else if (key == "mouse_sensitivity_pct") {
            try { cfg.mouse_sensitivity_pct = std::stoi(val); } catch (...) {}
        }
    }
    return true;
}

bool SaveConfig(const std::string& path_utf8, const AppConfig& cfg) {
    EnsureParentDir(path_utf8);
    FILE* f = OpenFileUtf8(path_utf8, "wb");
    if (!f) return false;

    std::ostringstream oss;
    oss << "[BorderlessKVM]\n";
    oss << "machine_id=" << cfg.machine_id << "\n";
    oss << "machine_name=" << cfg.machine_name << "\n";
    oss << "security_key=" << cfg.security_key << "\n";
    oss << "udp_port=" << cfg.udp_port << "\n";
    oss << "tcp_port=" << cfg.tcp_port << "\n";
    oss << "layout_mode=" << (cfg.layout_mode == LayoutMode::Grid2x2 ? "grid2x2" : "row1x4") << "\n";
    oss << "layout_version=" << cfg.layout_version << "\n";

    oss << "layout_order=";
    for (size_t i = 0; i < cfg.layout_order.size(); ++i) {
        if (i > 0) oss << ",";
        oss << cfg.layout_order[i];
    }
    oss << "\n";

    oss << "manual_peers=";
    for (size_t i = 0; i < cfg.manual_peers.size(); ++i) {
        if (i > 0) oss << ",";
        oss << cfg.manual_peers[i];
    }
    oss << "\n";

    oss << "enable_sharing=" << (cfg.enable_sharing ? 1 : 0) << "\n";
    oss << "avoid_corners=" << (cfg.avoid_corners ? 1 : 0) << "\n";
    oss << "corner_deadzone_px=" << cfg.corner_deadzone_px << "\n";
    oss << "share_clipboard_text=" << (cfg.share_clipboard_text ? 1 : 0) << "\n";
    oss << "share_clipboard_image=" << (cfg.share_clipboard_image ? 1 : 0) << "\n";
    oss << "share_files=" << (cfg.share_files ? 1 : 0) << "\n";
    oss << "enable_edge_drag_drop=" << (cfg.enable_edge_drag_drop ? 1 : 0) << "\n";
    oss << "receive_dir=" << cfg.receive_dir << "\n";
    oss << "start_minimized=" << (cfg.start_minimized ? 1 : 0) << "\n";
    oss << "auto_start=" << (cfg.auto_start ? 1 : 0) << "\n";
    oss << "enable_hotkeys=" << (cfg.enable_hotkeys ? 1 : 0) << "\n";
    oss << "show_focus_glow=" << (cfg.show_focus_glow ? 1 : 0) << "\n";
    oss << "auto_mouse_sensitivity=" << (cfg.auto_mouse_sensitivity ? 1 : 0) << "\n";
    oss << "mouse_sensitivity_pct=" << cfg.mouse_sensitivity_pct << "\n";

    std::string data = oss.str();
    size_t written = std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    return written == data.size();
}

} // namespace bkvm
