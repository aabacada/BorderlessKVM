#include "core/layout.h"

#include <algorithm>
#include <cmath>

namespace bkvm {

namespace {

inline double Clamp01(double v) {
    if (!std::isfinite(v)) return 0.5;
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

bool IsOnline(uint64_t id, const std::vector<MachineInfo>& machines) {
    for (const auto& m : machines) {
        if (m.id == id && m.online) return true;
    }
    return false;
}

} // namespace

Edge OppositeEdge(Edge e) {
    switch (e) {
        case Edge::Left: return Edge::Right;
        case Edge::Right: return Edge::Left;
        case Edge::Top: return Edge::Bottom;
        case Edge::Bottom: return Edge::Top;
        default: return Edge::None;
    }
}

EdgeCrossing CheckEdgeCrossing(
    const ScreenRect& screen,
    int32_t x, int32_t y,
    int32_t dx, int32_t dy) {
    EdgeCrossing result;
    if (!screen.valid()) return result;

    const int32_t left = screen.left;
    const int32_t right = screen.right() - 1;
    const int32_t top = screen.top;
    const int32_t bottom = screen.bottom() - 1;

    const int32_t nx = x + dx;
    const int32_t ny = y + dy;

    if ((x <= left || nx <= left) && dx < 0) {
        result.edge = Edge::Left;
        result.norm_pos = Clamp01(double(y - screen.top) / double(std::max(1, screen.height - 1)));
        return result;
    }
    if ((x >= right || nx >= right) && dx > 0) {
        result.edge = Edge::Right;
        result.norm_pos = Clamp01(double(y - screen.top) / double(std::max(1, screen.height - 1)));
        return result;
    }
    if ((y <= top || ny <= top) && dy < 0) {
        result.edge = Edge::Top;
        result.norm_pos = Clamp01(double(x - screen.left) / double(std::max(1, screen.width - 1)));
        return result;
    }
    if ((y >= bottom || ny >= bottom) && dy > 0) {
        result.edge = Edge::Bottom;
        result.norm_pos = Clamp01(double(x - screen.left) / double(std::max(1, screen.width - 1)));
        return result;
    }
    return result;
}

Point2D MapEntryPosition(const ScreenRect& target_screen, Edge entry_edge, double norm_pos) {
    Point2D pt;
    double n = Clamp01(norm_pos);
    int32_t inset = 6;
    switch (entry_edge) {
        case Edge::Left:
            pt.x = target_screen.left + inset;
            pt.y = target_screen.top + static_cast<int32_t>(std::llround(n * double(std::max(1, target_screen.height - 1))));
            break;
        case Edge::Right:
            pt.x = target_screen.right() - 1 - inset;
            pt.y = target_screen.top + static_cast<int32_t>(std::llround(n * double(std::max(1, target_screen.height - 1))));
            break;
        case Edge::Top:
            pt.x = target_screen.left + static_cast<int32_t>(std::llround(n * double(std::max(1, target_screen.width - 1))));
            pt.y = target_screen.top + inset;
            break;
        case Edge::Bottom:
            pt.x = target_screen.left + static_cast<int32_t>(std::llround(n * double(std::max(1, target_screen.width - 1))));
            pt.y = target_screen.bottom() - 1 - inset;
            break;
        default:
            pt.x = target_screen.left + target_screen.width / 2;
            pt.y = target_screen.top + target_screen.height / 2;
            break;
    }
    pt.x = std::clamp(pt.x, target_screen.left, target_screen.right() - 1);
    pt.y = std::clamp(pt.y, target_screen.top, target_screen.bottom() - 1);
    return pt;
}

void LayoutManager::SetMode(LayoutMode mode) {
    mode_ = mode;
}

void LayoutManager::SetOrder(const std::vector<uint64_t>& ids) {
    order_.clear();
    for (uint64_t id : ids) {
        if (id == 0) continue;
        if (std::find(order_.begin(), order_.end(), id) == order_.end()) {
            order_.push_back(id);
            if (order_.size() >= kMaxMachines) break;
        }
    }
}

void LayoutManager::EnsureMachine(uint64_t id) {
    if (id == 0) return;
    if (std::find(order_.begin(), order_.end(), id) != order_.end()) return;
    if (order_.size() < kMaxMachines) {
        order_.push_back(id);
    }
}

bool LayoutManager::EnsureOnlineMachine(uint64_t id, const std::vector<MachineInfo>& online_machines) {
    if (id == 0) return false;
    if (std::find(order_.begin(), order_.end(), id) != order_.end()) return false;
    if (order_.size() >= kMaxMachines) {
        for (size_t i = order_.size(); i > 0; --i) {
            uint64_t cid = order_[i - 1];
            if (!IsOnline(cid, online_machines)) {
                order_.erase(order_.begin() + static_cast<ptrdiff_t>(i - 1));
                break;
            }
        }
    }
    if (order_.size() < kMaxMachines) {
        order_.push_back(id);
        return true;
    }
    return false;
}

bool LayoutManager::RemoveMachine(uint64_t id) {
    if (id == 0) return false;
    auto it = std::find(order_.begin(), order_.end(), id);
    if (it == order_.end()) return false;
    order_.erase(it);
    return true;
}

void LayoutManager::ReorderSlot(size_t from_idx, size_t to_idx) {
    if (from_idx >= order_.size() || to_idx >= order_.size() || from_idx == to_idx) return;
    std::swap(order_[from_idx], order_[to_idx]);
}

bool LayoutManager::ApplyRemoteLayout(uint64_t remote_version, LayoutMode mode, const std::vector<uint64_t>& ids) {
    if (remote_version == 0 || remote_version < version_) {
        return false;
    }
    if (remote_version == version_) {
        return false;
    }
    mode_ = mode;
    SetOrder(ids);
    version_ = remote_version;
    return true;
}

void LayoutManager::EnsureDeterministicDefaultOrder(const std::vector<uint64_t>& known_ids) {
    if (version_ != 0) return;
    std::vector<uint64_t> unique;
    for (uint64_t id : known_ids) {
        if (id == 0) continue;
        if (std::find(unique.begin(), unique.end(), id) == unique.end()) {
            unique.push_back(id);
        }
    }
    std::sort(unique.begin(), unique.end());
    if (unique.size() > kMaxMachines) unique.resize(kMaxMachines);
    order_ = std::move(unique);
}

std::vector<uint64_t> LayoutManager::BuildSlots(size_t max_slots) const {
    std::vector<uint64_t> slots = order_;
    if (slots.size() > max_slots) slots.resize(max_slots);
    return slots;
}

std::optional<uint64_t> LayoutManager::FindNeighbor(
    uint64_t current_id,
    Edge edge,
    const std::vector<MachineInfo>& online_machines) const {
    if (edge == Edge::None) return std::nullopt;

    auto it = std::find(order_.begin(), order_.end(), current_id);
    if (it == order_.end()) return std::nullopt;
    int idx = static_cast<int>(std::distance(order_.begin(), it));
    int count = static_cast<int>(order_.size());

    if (mode_ == LayoutMode::Row1x4) {
        if (edge == Edge::Left) {
            for (int i = idx - 1; i >= 0; --i) {
                if (IsOnline(order_[i], online_machines)) return order_[i];
            }
        } else if (edge == Edge::Right) {
            for (int i = idx + 1; i < count; ++i) {
                if (IsOnline(order_[i], online_machines)) return order_[i];
            }
        }
        return std::nullopt;
    }

    // Grid2x2: [0 1] / [2 3]
    int row = idx / 2;
    int col = idx % 2;
    int nrow = row, ncol = col;
    if (edge == Edge::Left) ncol -= 1;
    else if (edge == Edge::Right) ncol += 1;
    else if (edge == Edge::Top) nrow -= 1;
    else if (edge == Edge::Bottom) nrow += 1;

    if (nrow < 0 || nrow > 1 || ncol < 0 || ncol > 1) return std::nullopt;
    int nidx = nrow * 2 + ncol;
    if (nidx < 0 || nidx >= count) return std::nullopt;
    if (IsOnline(order_[nidx], online_machines)) {
        return order_[nidx];
    }
    return std::nullopt;
}

} // namespace bkvm
