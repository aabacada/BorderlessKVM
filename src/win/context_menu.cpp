#include "win/context_menu.h"
#include "win/utf8_util.h"

#include <algorithm>
#include <mutex>
#include <windows.h>

namespace bkvm {
namespace win {

namespace {

constexpr size_t kMaxMenuPeers = 4;
constexpr size_t kMaxCleanupSlots = 8;

std::mutex g_menu_mutex;
std::string g_last_sig;
bool g_initialized = false;

std::wstring GetExePath() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    return std::wstring(buf, n);
}

void DeleteRegTreeRecursive(HKEY root, const std::wstring& subkey) {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_READ | DELETE, &hkey) != ERROR_SUCCESS) {
        return;
    }
    wchar_t child_name[256];
    for (;;) {
        DWORD name_len = ARRAYSIZE(child_name);
        LONG rc = RegEnumKeyExW(hkey, 0, child_name, &name_len, nullptr, nullptr, nullptr, nullptr);
        if (rc != ERROR_SUCCESS) break;
        DeleteRegTreeRecursive(root, subkey + L"\\" + child_name);
    }
    RegCloseKey(hkey);
    RegDeleteKeyW(root, subkey.c_str());
}

void SetRegSz(HKEY hkey, const wchar_t* name, const std::wstring& value) {
    DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    RegSetValueExW(hkey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
}

void WriteSendMenuVerb(const std::wstring& base_shell_key,
                       size_t slot_idx,
                       const ContextMenuPeer& peer,
                       const std::wstring& exe_path) {
    std::wstring verb_key = base_shell_key + L"\\BorderlessKVM_Send_" + std::to_wstring(slot_idx);
    HKEY hverb = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, verb_key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hverb, nullptr) != ERROR_SUCCESS) {
        return;
    }
    std::string label_utf8 = "\xE4\xBC\xA0\xE9\x80\x81\xE5\x88\xB0 " + peer.name; // "传送到 "
    SetRegSz(hverb, nullptr, Utf8ToWide(label_utf8));
    std::wstring icon_val = L"\"" + exe_path + L"\",0";
    SetRegSz(hverb, L"Icon", icon_val);
    RegCloseKey(hverb);

    std::wstring cmd_key = verb_key + L"\\command";
    HKEY hcmd = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, cmd_key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hcmd, nullptr) == ERROR_SUCCESS) {
        std::wstring cmd = L"\"" + exe_path + L"\" --send-to " + std::to_wstring(peer.id) + L" \"%1\"";
        SetRegSz(hcmd, nullptr, cmd);
        RegCloseKey(hcmd);
    }
}

void ClearSlot(size_t slot_idx) {
    std::wstring suffix = L"BorderlessKVM_Send_" + std::to_wstring(slot_idx);
    DeleteRegTreeRecursive(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\" + suffix);
    DeleteRegTreeRecursive(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\" + suffix);
}

} // namespace

void SyncExplorerContextMenu(const std::vector<ContextMenuPeer>& online_peers) {
    std::wstring exe = GetExePath();
    if (exe.empty()) return;

    size_t count = std::min(online_peers.size(), kMaxMenuPeers);
    std::string sig = WideToUtf8(exe) + "|";
    for (size_t i = 0; i < count; ++i) {
        sig += std::to_string(online_peers[i].id) + ":" + online_peers[i].name + ";";
    }

    std::lock_guard<std::mutex> lk(g_menu_mutex);
    if (g_initialized && sig == g_last_sig) return;

    for (size_t i = 0; i < count; ++i) {
        WriteSendMenuVerb(L"Software\\Classes\\*\\shell", i, online_peers[i], exe);
        WriteSendMenuVerb(L"Software\\Classes\\Directory\\shell", i, online_peers[i], exe);
    }
    for (size_t i = count; i < kMaxCleanupSlots; ++i) {
        ClearSlot(i);
    }

    g_last_sig = std::move(sig);
    g_initialized = true;
}

void ClearExplorerContextMenu() {
    std::lock_guard<std::mutex> lk(g_menu_mutex);
    for (size_t i = 0; i < kMaxCleanupSlots; ++i) {
        ClearSlot(i);
    }
    g_last_sig.clear();
    g_initialized = false;
}

} // namespace win
} // namespace bkvm
