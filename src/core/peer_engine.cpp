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
    return prev;
}

void PeerEngine::ReturnToLocal() {
    std::lock_guard<std::mutex> lock(mutex_);
    mode_ = FocusMode::Local;
    target_id_ = 0;
    controller_id_ = 0;
    ++focus_epoch_;
    pressed_keys_.clear();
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

} // namespace bkvm
