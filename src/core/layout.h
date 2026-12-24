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
    int32_t dx, int32_t dy);

Point2D MapEntryPosition(const ScreenRect& target_screen, Edge entry_edge, double norm_pos);

class LayoutManager {
public:
    void SetMode(LayoutMode mode);
    LayoutMode Mode() const { return mode_; }

    void SetOrder(const std::vector<uint64_t>& ids);
    const std::vector<uint64_t>& Order() const { return order_; }

    void EnsureMachine(uint64_t id);
    bool EnsureOnlineMachine(uint64_t id, const std::vector<MachineInfo>& online_machines);
    bool RemoveMachine(uint64_t id);
    void ReorderSlot(size_t from_idx, size_t to_idx);

    uint64_t Version() const { return version_; }
    void SetVersion(uint64_t v) { version_ = v; }
    uint64_t BumpVersion() { return ++version_; }

    // Returns true if the remote layout was newer and applied.
    bool ApplyRemoteLayout(uint64_t remote_version, LayoutMode mode, const std::vector<uint64_t>& ids);
    // When version_ == 0 (unconfigured), sorts known machines deterministically by ID.
    void EnsureDeterministicDefaultOrder(const std::vector<uint64_t>& known_ids);

    std::optional<uint64_t> FindNeighbor(
        uint64_t current_id,
        Edge edge,
        const std::vector<MachineInfo>& online_machines) const;

    std::vector<uint64_t> BuildSlots(size_t max_slots = kMaxMachines) const;

private:
    LayoutMode mode_ = LayoutMode::Row1x4;
    std::vector<uint64_t> order_;
    uint64_t version_ = 0;
};

} // namespace bkvm
