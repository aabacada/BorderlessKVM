#pragma once

#include <string>
#include <vector>

namespace bkvm {
namespace win {

// Extracts currently selected files/folders from the active Windows Explorer
// or Desktop ShellView via Shell COM (without modifying the clipboard).
bool TryGetDraggedExplorerFiles(std::vector<std::string>& out_paths_utf8);

} // namespace win
} // namespace bkvm
