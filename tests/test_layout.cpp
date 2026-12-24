#include "core/layout.h"
#include "core/peer_engine.h"
#include "test_harness.h"

#include <cmath>

using namespace bkvm;

bool TestLayout() {
    // 1. 1x4 Row layout with offline skipping
    LayoutManager lm;
    lm.SetMode(LayoutMode::Row1x4);
    lm.SetOrder({1, 2, 3, 4});

    std::vector<MachineInfo> online = {
        {1, "A", "10.0.0.1", 24801, true, true, {}},
        {3, "C", "10.0.0.3", 24801, true, true, {}},
        {4, "D", "10.0.0.4", 24801, true, true, {}},
    };
    auto r1 = lm.FindNeighbor(1, Edge::Right, online);
    CHECK(r1.has_value() && *r1 == 3);
    auto l3 = lm.FindNeighbor(3, Edge::Left, online);
    CHECK(l3.has_value() && *l3 == 1);
    CHECK(!lm.FindNeighbor(1, Edge::Left, online).has_value());
    CHECK(!lm.FindNeighbor(1, Edge::Top, online).has_value());

    // 2. 2x2 Grid layout
    lm.SetMode(LayoutMode::Grid2x2);
    online.push_back({2, "B", "10.0.0.2", 24801, true, true, {}});
    CHECK(*lm.FindNeighbor(1, Edge::Right, online) == 2);
    CHECK(*lm.FindNeighbor(1, Edge::Bottom, online) == 3);
    CHECK(*lm.FindNeighbor(4, Edge::Top, online) == 2);
    CHECK(*lm.FindNeighbor(4, Edge::Left, online) == 3);

    // 3. Reorder slots
    lm.ReorderSlot(0, 1);
    CHECK_EQ(lm.Order()[0], 2u);
    CHECK_EQ(lm.Order()[1], 1u);

    // 4. Screen corners cross freely without corner dead-zone
    ScreenRect scr{0, 0, 1920, 1080};
    auto c1 = CheckEdgeCrossing(scr, 1919, 10, 5, 0);
    CHECK_EQ(static_cast<int>(c1.edge), static_cast<int>(Edge::Right));
    auto c2 = CheckEdgeCrossing(scr, 0, 1070, -5, 0);
    CHECK_EQ(static_cast<int>(c2.edge), static_cast<int>(Edge::Left));
    auto c3 = CheckEdgeCrossing(scr, 1919, 1075, 5, 0);
    CHECK_EQ(static_cast<int>(c3.edge), static_cast<int>(Edge::Right));

    // Mid-right edge crossing succeeds with proper normalized Y
    auto c4 = CheckEdgeCrossing(scr, 1919, 540, 4, 0);
    CHECK_EQ(static_cast<int>(c4.edge), static_cast<int>(Edge::Right));
    CHECK(std::fabs(c4.norm_pos - 0.5) < 0.01);

    // 5. Negative multi-monitor virtual screen mapping (6px inset)
    ScreenRect multi{-1920, -200, 3840, 1440};
    Point2D entry = MapEntryPosition(multi, Edge::Left, 0.5);
    CHECK_EQ(entry.x, -1914);
    CHECK(entry.y >= 515 && entry.y <= 525);

    // 6. Inclusive edge crossing when clamped delta ends exactly on boundary
    auto c5 = CheckEdgeCrossing(scr, 1915, 540, 4, 0); // nx = 1919 == right
    CHECK_EQ(static_cast<int>(c5.edge), static_cast<int>(Edge::Right));
    auto c6 = CheckEdgeCrossing(scr, 4, 540, -4, 0); // nx = 0 == left
    CHECK_EQ(static_cast<int>(c6.edge), static_cast<int>(Edge::Left));

    // 7. Deterministic default order when version == 0
    LayoutManager lm2;
    lm2.EnsureDeterministicDefaultOrder({300, 100, 200});
    CHECK_EQ(lm2.Order().size(), 3u);
    CHECK_EQ(lm2.Order()[0], 100u);
    CHECK_EQ(lm2.Order()[1], 200u);
    CHECK_EQ(lm2.Order()[2], 300u);

    // 8. Versioned LayoutSync merge rejects stale versions and accepts newer
    CHECK(lm2.ApplyRemoteLayout(2, LayoutMode::Grid2x2, {200, 300, 100}));
    CHECK_EQ(lm2.Version(), 2u);
    CHECK_EQ(static_cast<int>(lm2.Mode()), static_cast<int>(LayoutMode::Grid2x2));
    CHECK_EQ(lm2.Order()[0], 200u);
    CHECK(!lm2.ApplyRemoteLayout(1, LayoutMode::Row1x4, {100, 200, 300}));
    CHECK(!lm2.ApplyRemoteLayout(2, LayoutMode::Row1x4, {100, 200, 300}));
    CHECK_EQ(lm2.Order()[0], 200u);

    // 9. PeerEngine peer-checked transitions, collision return value, and epoch tracking
    PeerEngine pe;
    CHECK_EQ(pe.GetFocusEpoch(), 0u);
    pe.EnterControllingRemote(10);
    CHECK(pe.IsControlling(10));
    CHECK(!pe.IsControlling(20));
    CHECK(!pe.IsControlledBy(10));
    CHECK_EQ(pe.GetFocusEpoch(), 1u);

    // Wrong peer must not clear ControllingRemote(10)
    CHECK(!pe.ReturnToLocalIfControlling(20));
    CHECK(pe.IsControlling(10));
    CHECK(!pe.ReturnToLocalIfControlledBy(10));
    CHECK(pe.IsControlling(10));

    // Simultaneous FocusEnter collision reports previous ControllingRemote state
    FocusMode prev = pe.EnterControlledByRemoteEx(20);
    CHECK_EQ(static_cast<int>(prev), static_cast<int>(FocusMode::ControllingRemote));
    CHECK(pe.IsControlledBy(20));
    CHECK(!pe.IsControlling(10));
    CHECK_EQ(pe.GetFocusEpoch(), 2u);

    // 10. Remote paste detection while ControlledByRemote
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 'V', false)); // no Ctrl
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 0xA2, false)); // LCTRL down
    CHECK(pe.TrackRemoteKeyAndCheckPaste(20, 'V', false)); // Ctrl+V down triggers
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 'V', true)); // keyup does not trigger
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(10, 'V', false)); // wrong peer ignored
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 0xA2, true)); // LCTRL up
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 'V', false)); // Ctrl released -> no trigger
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 0xA0, false)); // LSHIFT down
    CHECK(pe.TrackRemoteKeyAndCheckPaste(20, 0x2D, false)); // Shift+Insert triggers
    CHECK(!pe.TrackRemoteKeyAndCheckPaste(20, 0xA0, true)); // LSHIFT up

    // Wrong peer must not clear ControlledByRemote(20)
    CHECK(!pe.ReturnToLocalIfControlledBy(10));
    CHECK(pe.IsControlledBy(20));
    CHECK(pe.ReturnToLocalIfControlledBy(20));
    CHECK_EQ(static_cast<int>(pe.GetFocusMode()), static_cast<int>(FocusMode::Local));
    CHECK_EQ(pe.GetFocusEpoch(), 3u);

    // 11. RemoveMachine and EnsureOnlineMachine (evicting offline slot when full at kMaxMachines)
    LayoutManager lm3;
    lm3.SetOrder({100, 200, 300, 400});
    lm3.SetVersion(5);

    // Adding an already-present machine is a no-op
    std::vector<MachineInfo> online_subset;
    MachineInfo m100; m100.id = 100; m100.online = true; m100.auth_ok = true;
    MachineInfo m300; m300.id = 300; m300.online = true; m300.auth_ok = true;
    MachineInfo m500; m500.id = 500; m500.online = true; m500.auth_ok = true;
    online_subset.push_back(m100);
    online_subset.push_back(m300);
    online_subset.push_back(m500);
    CHECK(!lm3.EnsureOnlineMachine(300, online_subset));
    CHECK_EQ(lm3.Order().size(), 4u);

    // Machine 200 and 400 are offline; reverse scan evicts last offline slot 400 and appends 500
    CHECK(lm3.EnsureOnlineMachine(500, online_subset));
    CHECK_EQ(lm3.Order().size(), 4u);
    CHECK_EQ(lm3.Order()[0], 100u);
    CHECK_EQ(lm3.Order()[1], 200u);
    CHECK_EQ(lm3.Order()[2], 300u);
    CHECK_EQ(lm3.Order()[3], 500u);

    // RemoveMachine removes present id and returns false when id not present
    CHECK(lm3.RemoveMachine(200));
    CHECK(!lm3.RemoveMachine(200));
    CHECK_EQ(lm3.Order().size(), 3u);
    CHECK_EQ(lm3.Order()[0], 100u);
    CHECK_EQ(lm3.Order()[1], 300u);
    CHECK_EQ(lm3.Order()[2], 500u);

    return true;
}
