#include "core/peer_engine.h"

namespace bkvm {

bool ClipboardGuard::ShouldIgnore(const crypto::Digest32& hash) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!has_last_) return false;
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - last_time_).count();
    if (elapsed <= 3000 && hash == last_hash_) {
        return true;
    }
    return false;
}

void ClipboardGuard::RecordRemoteReceived(const crypto::Digest32& hash) {
    std::lock_guard<std::mutex> lock(mutex_);
    last_hash_ = hash;
    has_last_ = true;
    last_time_ = std::chrono::steady_clock::now();
}

FocusMode PeerEngine::GetFocusMode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mode_;
}

uint64_t PeerEngine::GetTargetId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return target_id_;
}

uint64_t PeerEngine::GetControllerId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return controller_id_;
}

uint64_t PeerEngine::GetFocusEpoch() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return focus_epoch_;
}

bool PeerEngine::IsControlling(uint64_t target_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mode_ == FocusMode::ControllingRemote && target_id_ == target_id;
}

bool PeerEngine::IsControlledBy(uint64_t controller_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mode_ == FocusMode::ControlledByRemote && controller_id_ == controller_id;
}

void PeerEngine::EnterControllingRemote(uint64_t target_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    mode_ = FocusMode::ControllingRemote;
    target_id_ = target_id;
    controller_id_ = 0;
    ++focus_epoch_;
    pressed_keys_.clear();
    remote_ctrl_ = remote_alt_ = remote_shift_ = false;
}

void PeerEngine::EnterControlledByRemote(uint64_t controller_id) {
    EnterControlledByRemoteEx(controller_id);
}

FocusMode PeerEngine::EnterControlledByRemoteEx(uint64_t controller_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    FocusMode prev = mode_;
    mode_ = FocusMode::ControlledByRemote;
    controller_id_ = controller_id;
    target_id_ = 0;
    ++focus_epoch_;
    pressed_keys_.clear();
    remote_ctrl_ = remote_alt_ = remote_shift_ = false;
    return prev;
}

void PeerEngine::ReturnToLocal() {
    std::lock_guard<std::mutex> lock(mutex_);
    mode_ = FocusMode::Local;
    target_id_ = 0;
    controller_id_ = 0;
    ++focus_epoch_;
    pressed_keys_.clear();
    remote_ctrl_ = remote_alt_ = remote_shift_ = false;
}

bool PeerEngine::ReturnToLocalIfControlling(uint64_t target_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mode_ != FocusMode::ControllingRemote || target_id_ != target_id) {
        return false;
    }
    mode_ = FocusMode::Local;
    target_id_ = 0;
    controller_id_ = 0;
    ++focus_epoch_;
    pressed_keys_.clear();
    remote_ctrl_ = remote_alt_ = remote_shift_ = false;
    return true;
}

bool PeerEngine::ReturnToLocalIfControlledBy(uint64_t controller_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mode_ != FocusMode::ControlledByRemote || controller_id_ != controller_id) {
        return false;
    }
    mode_ = FocusMode::Local;
    target_id_ = 0;
    controller_id_ = 0;
    ++focus_epoch_;
    pressed_keys_.clear();
    remote_ctrl_ = remote_alt_ = remote_shift_ = false;
    return true;
}

bool PeerEngine::HandlePeerDisconnected(uint64_t peer_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if ((mode_ == FocusMode::ControllingRemote && target_id_ == peer_id) ||
        (mode_ == FocusMode::ControlledByRemote && controller_id_ == peer_id)) {
        mode_ = FocusMode::Local;
        target_id_ = 0;
        controller_id_ = 0;
        ++focus_epoch_;
        pressed_keys_.clear();
        remote_ctrl_ = remote_alt_ = remote_shift_ = false;
        return true;
    }
    return false;
}

void PeerEngine::TrackLocalKeyPressed(uint16_t vk) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mode_ == FocusMode::ControllingRemote) {
        pressed_keys_.insert(vk);
    }
}

void PeerEngine::TrackLocalKeyReleased(uint16_t vk) {
    std::lock_guard<std::mutex> lock(mutex_);
    pressed_keys_.erase(vk);
}

bool PeerEngine::HasPressedRemoteKeys() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !pressed_keys_.empty();
}

std::set<uint16_t> PeerEngine::TakePressedRemoteKeys() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::set<uint16_t> copy;
    copy.swap(pressed_keys_);
    return copy;
}

bool PeerEngine::TrackRemoteKeyAndCheckPaste(uint64_t controller_id, uint16_t vk, bool is_up) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mode_ != FocusMode::ControlledByRemote || controller_id_ != controller_id) {
        return false;
    }
    constexpr uint16_t kCtrl = 0x11;
    constexpr uint16_t kLControl = 0xA2;
    constexpr uint16_t kRControl = 0xA3;
    constexpr uint16_t kShift = 0x10;
    constexpr uint16_t kLShift = 0xA0;
    constexpr uint16_t kRShift = 0xA1;
    constexpr uint16_t kMenu = 0x12;
    constexpr uint16_t kLMenu = 0xA4;
    constexpr uint16_t kRMenu = 0xA5;
    constexpr uint16_t kInsert = 0x2D;

    if (vk == kCtrl || vk == kLControl || vk == kRControl) {
        remote_ctrl_ = !is_up;
        return false;
    }
    if (vk == kShift || vk == kLShift || vk == kRShift) {
        remote_shift_ = !is_up;
        return false;
    }
    if (vk == kMenu || vk == kLMenu || vk == kRMenu) {
        remote_alt_ = !is_up;
        return false;
    }
    if (!is_up) {
        bool is_paste = (remote_ctrl_ && !remote_alt_ && !remote_shift_ && vk == 'V') ||
                        (remote_shift_ && !remote_ctrl_ && !remote_alt_ && vk == kInsert);
        if (is_paste) {
            return true;
        }
    }
    return false;
}

} // namespace bkvm
