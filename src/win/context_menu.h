#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bkvm {
namespace win {

struct ContextMenuPeer {
    uint64_t id = 0;
    std::string name;
};

// Registers or updates Explorer file/folder right-click menu entries ("传送到 <name>")
// under HKEY_CURRENT_USER\Software\Classes\*\shell and Directory\shell.
void SyncExplorerContextMenu(const std::vector<ContextMenuPeer>& online_peers);

// Removes all BorderlessKVM right-click menu entries from HKCU.
void ClearExplorerContextMenu();

} // namespace win
} // namespace bkvm
