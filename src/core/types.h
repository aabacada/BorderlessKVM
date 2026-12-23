#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bkvm {

constexpr uint32_t kProtocolMagic = 0x4D564B42u;   // 'BKVM' LE
constexpr uint32_t kDiscoveryMagic = 0x44564B42u;  // 'BKVD' LE
constexpr uint16_t kProtocolVersion = 1;
constexpr size_t kMaxMachines = 4;

constexpr uint16_t kDefaultUdpPort = 24800;
constexpr uint16_t kDefaultTcpPort = 24801;

constexpr size_t kFileChunkSize = 64 * 1024;
constexpr size_t kMaxControlFrameBytes = 1 * 1024 * 1024;
constexpr size_t kMaxDataFrameBytes = 64 * 1024 * 1024;
constexpr uint64_t kSyncPasteMaxBytes = 100ULL * 1024 * 1024;

enum class LayoutMode : uint8_t {
    Row1x4 = 0,
    Grid2x2 = 1,
};

enum class Edge : uint8_t {
    None = 0,
    Left = 1,
    Right = 2,
    Top = 3,
    Bottom = 4,
};

enum class ChannelType : uint8_t {
    Control = 1,
    Data = 2,
};

enum class FileTransferMode : uint8_t {
    ClipPaste = 0,
    DragDrop = 1,
};

struct ScreenRect {
    int32_t left = 0;
    int32_t top = 0;
    int32_t width = 1920;
    int32_t height = 1080;

    int32_t right() const { return left + width; }
    int32_t bottom() const { return top + height; }
    bool valid() const { return width > 0 && height > 0; }
};

struct Point2D {
    int32_t x = 0;
    int32_t y = 0;
};

struct MachineInfo {
    uint64_t id = 0;
    std::string name;
    std::string ip;
    uint16_t port = kDefaultTcpPort;
    bool online = false;
    bool auth_ok = true;
    ScreenRect virtual_screen;
};

struct AppConfig {
    uint64_t machine_id = 0;
    std::string machine_name;
    std::string security_key;
    uint16_t udp_port = kDefaultUdpPort;
    uint16_t tcp_port = kDefaultTcpPort;
    LayoutMode layout_mode = LayoutMode::Row1x4;
    std::vector<uint64_t> layout_order;
    std::vector<std::string> manual_peers;
    bool enable_sharing = true;
    bool avoid_corners = true;
    int corner_deadzone_px = 48;
    bool share_clipboard_text = true;
    bool share_clipboard_image = true;
    bool share_files = true;
    bool enable_edge_drag_drop = true;
    std::string receive_dir;
    bool start_minimized = false;
    bool auto_start = false;
    uint64_t layout_version = 0;
    bool enable_hotkeys = true;
    bool show_focus_glow = true;
    bool auto_mouse_sensitivity = true;
    int mouse_sensitivity_pct = 100; // 50..200
};

struct FileClipOfferInfo {
    uint64_t offer_id = 0;
    uint64_t from_id = 0;
    uint64_t total_bytes = 0;
    uint32_t total_files = 0;
    std::vector<std::string> root_names;
};

enum class MouseButtonKind : uint8_t {
    Left = 1,
    Right = 2,
    Middle = 3,
    X1 = 4,
    X2 = 5,
};

struct MouseMoveRelMsg {
    int32_t dx = 0;
    int32_t dy = 0;
};

struct MouseMoveAbsMsg {
    double norm_x = 0.0;
    double norm_y = 0.0;
};

struct MouseButtonMsg {
    MouseButtonKind button = MouseButtonKind::Left;
    bool is_down = false;
};

struct MouseWheelMsg {
    int32_t delta = 0;
    bool horizontal = false;
};

struct KeyEventMsg {
    uint16_t vk = 0;
    uint16_t scan = 0;
    bool is_up = false;
    bool is_extended = false;
};

struct FocusEnterMsg {
    uint64_t from_id = 0;
    Edge entry_edge = Edge::Left;
    double norm_pos = 0.5;
};

struct FocusSwitchMsg {
    uint64_t from_id = 0;
    Edge exit_edge = Edge::Right;
    double norm_pos = 0.5;
    bool is_dragging = false;
};

struct FileTransferProgress {
    uint64_t transfer_id = 0;
    uint64_t peer_id = 0;
    bool is_sending = false;
    FileTransferMode mode = FileTransferMode::ClipPaste;
    std::string current_name;
    uint64_t bytes_done = 0;
    uint64_t total_bytes = 0;
    uint32_t files_done = 0;
    uint32_t total_files = 0;
    double bytes_per_sec = 0.0;
    bool finished = false;
    bool canceled = false;
    bool failed = false;
    std::string error_message;
    std::string target_dir;
    std::vector<std::string> output_paths;
};

} // namespace bkvm
