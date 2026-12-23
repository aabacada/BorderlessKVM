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

    void EnterControllingRemote(uint64_t target_id);
    void EnterControlledByRemote(uint64_t controller_id);
    void ReturnToLocal();

    // Returns true if peer_id was the active target/controller and focus reset to Local
    bool HandlePeerDisconnected(uint64_t peer_id);

    void TrackLocalKeyPressed(uint16_t vk);
    void TrackLocalKeyReleased(uint16_t vk);
    bool HasPressedRemoteKeys() const;
    std::set<uint16_t> TakePressedRemoteKeys();

    ClipboardGuard& ClipGuard() { return clip_guard_; }

private:
    mutable std::mutex mutex_;
    FocusMode mode_ = FocusMode::Local;
    uint64_t target_id_ = 0;
    uint64_t controller_id_ = 0;
    std::set<uint16_t> pressed_keys_;
    ClipboardGuard clip_guard_;
};

} // namespace bkvm
