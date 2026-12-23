#pragma once

#include "core/types.h"

#include <optional>
#include <vector>

namespace bkvm {

struct EdgeCrossing {
    Edge edge = Edge::None;
    double norm_pos = 0.5;
};

Edge OppositeEdge(Edge e);

EdgeCrossing CheckEdgeCrossing(
    const ScreenRect& screen,
    int32_t x, int32_t y,
    int32_t dx, int32_t dy,
    bool avoid_corners,
    int corner_deadzone_px);

Point2D MapEntryPosition(const ScreenRect& target_screen, Edge entry_edge, double norm_pos);

class LayoutManager {
public:
    void SetMode(LayoutMode mode);
    LayoutMode Mode() const { return mode_; }

    void SetOrder(const std::vector<uint64_t>& ids);
    const std::vector<uint64_t>& Order() const { return order_; }

    void EnsureMachine(uint64_t id);
    void ReorderSlot(size_t from_idx, size_t to_idx);

    std::optional<uint64_t> FindNeighbor(
        uint64_t current_id,
        Edge edge,
        const std::vector<MachineInfo>& online_machines) const;

    std::vector<uint64_t> BuildSlots(size_t max_slots = kMaxMachines) const;

private:
    LayoutMode mode_ = LayoutMode::Row1x4;
    std::vector<uint64_t> order_;
};

} // namespace bkvm
