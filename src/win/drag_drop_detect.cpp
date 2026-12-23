#include "win/drag_drop_detect.h"
#include "win/utf8_util.h"

#include <windows.h>
#include <exdisp.h>
#include <objbase.h>
#include <servprov.h>
#include <shellapi.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace bkvm {
namespace win {

namespace {

bool ExtractHdropFromBrowser(IWebBrowserApp* browser, std::vector<std::string>& out_paths) {
    IServiceProvider* sp = nullptr;
    if (FAILED(browser->QueryInterface(IID_IServiceProvider, reinterpret_cast<void**>(&sp))) || !sp) {
        return false;
    }

    IShellBrowser* sb = nullptr;
    HRESULT hr = sp->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, reinterpret_cast<void**>(&sb));
    sp->Release();
    if (FAILED(hr) || !sb) return false;

    IShellView* sv = nullptr;
    hr = sb->QueryActiveShellView(&sv);
    sb->Release();
    if (FAILED(hr) || !sv) return false;

    IDataObject* dobj = nullptr;
    hr = sv->GetItemObject(SVGIO_SELECTION, IID_IDataObject, reinterpret_cast<void**>(&dobj));
    sv->Release();
    if (FAILED(hr) || !dobj) return false;

    FORMATETC fmt{};
    fmt.cfFormat = CF_HDROP;
    fmt.ptd = nullptr;
    fmt.dwAspect = DVASPECT_CONTENT;
    fmt.lindex = -1;
    fmt.tymed = TYMED_HGLOBAL;

    STGMEDIUM stg{};
    bool ok = false;
    if (SUCCEEDED(dobj->GetData(&fmt, &stg)) && stg.hGlobal) {
        HDROP hdrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
        if (hdrop) {
            UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring path(len, L'\0');
                    DragQueryFileW(hdrop, i, &path[0], len + 1);
                    out_paths.push_back(WideToUtf8(path));
                }
            }
            GlobalUnlock(stg.hGlobal);
            ok = !out_paths.empty();
        }
        ReleaseStgMedium(&stg);
    }
    dobj->Release();
    return ok;
}

bool IsDesktopWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) return true;
    HWND parent = GetParent(hwnd);
    if (parent) {
        GetClassNameW(parent, cls, 64);
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"SHELLDLL_DefView") == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

bool TryGetDraggedExplorerFiles(std::vector<std::string>& out_paths_utf8) {
    out_paths_utf8.clear();
    HWND fg = GetForegroundWindow();
    if (!fg) return false;

    IShellWindows* sw = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                  IID_IShellWindows, reinterpret_cast<void**>(&sw));
    if (FAILED(hr) || !sw) return false;

    bool found = false;

    // 1. Check matching Explorer window
    long count = 0;
    if (SUCCEEDED(sw->get_Count(&count))) {
        for (long i = 0; i < count; ++i) {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = i;
            IDispatch* disp = nullptr;
            if (SUCCEEDED(sw->Item(v, &disp)) && disp) {
                IWebBrowserApp* wb = nullptr;
                if (SUCCEEDED(disp->QueryInterface(IID_IWebBrowserApp, reinterpret_cast<void**>(&wb))) && wb) {
                    SHANDLE_PTR hwnd_ptr = 0;
                    if (SUCCEEDED(wb->get_HWND(&hwnd_ptr)) &&
                        reinterpret_cast<HWND>(hwnd_ptr) == fg) {
                        found = ExtractHdropFromBrowser(wb, out_paths_utf8);
                    }
                    wb->Release();
                }
                disp->Release();
            }
            VariantClear(&v);
            if (found) break;
        }
    }

    // 2. Fallback to Desktop shell view
    if (!found && IsDesktopWindow(fg)) {
        VARIANT empty_var, loc_var;
        VariantInit(&empty_var);
        VariantInit(&loc_var);
        loc_var.vt = VT_I4;
        loc_var.lVal = CSIDL_DESKTOP;
        long desktop_hwnd = 0;
        IDispatch* disp = nullptr;
        if (SUCCEEDED(sw->FindWindowSW(&loc_var, &empty_var, SWC_DESKTOP, &desktop_hwnd, SWFO_NEEDDISPATCH, &disp)) && disp) {
            IWebBrowserApp* wb = nullptr;
            if (SUCCEEDED(disp->QueryInterface(IID_IWebBrowserApp, reinterpret_cast<void**>(&wb))) && wb) {
                found = ExtractHdropFromBrowser(wb, out_paths_utf8);
                wb->Release();
            }
            disp->Release();
        }
        VariantClear(&empty_var);
        VariantClear(&loc_var);
    }

    sw->Release();
    return found;
}

} // namespace win
} // namespace bkvm
