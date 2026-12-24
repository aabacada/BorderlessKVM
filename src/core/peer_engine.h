#pragma once

#include "core/crypto.h"
#include "core/layout.h"
#include "core/types.h"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>

namespace bkvm {

enum class FocusMode {
    Local,
    ControllingRemote,
    ControlledByRemote,
};

struct ClipboardGuard {
    bool ShouldIgnore(const crypto::Digest32& hash);
    void RecordRemoteReceived(const crypto::Digest32& hash);

private:
    std::mutex mutex_;
    crypto::Digest32 last_hash_{};
    bool has_last_ = false;
    std::chrono::steady_clock::time_point last_time_{};
};

class PeerEngine {
public:
    PeerEngine() = default;

    FocusMode GetFocusMode() const;
    uint64_t GetTargetId() const;
    uint64_t GetControllerId() const;
    uint64_t GetFocusEpoch() const;
    bool IsControlling(uint64_t target_id) const;
    bool IsControlledBy(uint64_t controller_id) const;

    void EnterControllingRemote(uint64_t target_id);
    void EnterControlledByRemote(uint64_t controller_id);
    FocusMode EnterControlledByRemoteEx(uint64_t controller_id);
    void ReturnToLocal();
    bool ReturnToLocalIfControlling(uint64_t target_id);
    bool ReturnToLocalIfControlledBy(uint64_t controller_id);

    // Returns true if peer_id was the active target/controller and focus reset to Local
    bool HandlePeerDisconnected(uint64_t peer_id);

    void TrackLocalKeyPressed(uint16_t vk);
    void TrackLocalKeyReleased(uint16_t vk);
    bool HasPressedRemoteKeys() const;
    std::set<uint16_t> TakePressedRemoteKeys();

    // Tracks remote-injected key state while ControlledByRemote and returns true
    // if this keydown is a paste shortcut (Ctrl+V or Shift+Insert).
    bool TrackRemoteKeyAndCheckPaste(uint64_t controller_id, uint16_t vk, bool is_up);

    ClipboardGuard& ClipGuard() { return clip_guard_; }

private:
    mutable std::mutex mutex_;
    FocusMode mode_ = FocusMode::Local;
    uint64_t target_id_ = 0;
    uint64_t controller_id_ = 0;
    uint64_t focus_epoch_ = 0;
    std::set<uint16_t> pressed_keys_;
    bool remote_ctrl_ = false;
    bool remote_alt_ = false;
    bool remote_shift_ = false;
    ClipboardGuard clip_guard_;
};

} // namespace bkvm
