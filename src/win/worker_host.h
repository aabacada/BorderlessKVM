#pragma once

#include <windows.h>

namespace bkvm {
namespace win {

// Entry point for the elevated --worker process launched by BorderlessKVMService.
// Runs input hooks on the active desktop (including Winlogon lock screen) and
// exposes a full-duplex OVERLAPPED Named Pipe for the desktop UI process.
int RunWorkerMain(HINSTANCE hinst);

} // namespace win
} // namespace bkvm
