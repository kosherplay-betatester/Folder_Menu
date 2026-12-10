#include "resident.h"

#include "menu.h"
#include "settings.h"
#include "trace.h"
#include "util.h"
#include "../res/resource.h"

#include <shellapi.h>

#include <cstring>
#include <utility>

namespace fm {

namespace {

constexpr UINT WM_APP_SHOW = WM_APP + 1;   // IPC window: something is waiting to be shown
constexpr UINT WM_APP_TRAY = WM_APP + 20;  // owner window: tray icon callback
constexpr UINT kTrayId = 1;

enum : UINT { kCmdOpen = 1, kCmdSettings, kCmdExit };

HINSTANCE g_inst;
HWND    g_ipc;
Request g_pending;        // newest request not yet shown
bool    g_hasPending;
bool    g_trayMenuPending;  // the tray icon's own menu was asked for
POINT   g_trayPt;
bool    g_envTrace;       // the resident's own FOLDERMENU_TRACE
bool    g_trayShown;
UINT    g_taskbarCreated;

// ---------------------------------------------------------------- tray icon

void AddTrayIcon()
{
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = MenuOwner();
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = static_cast<HICON>(LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                              GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    lstrcpynW(nid.szTip, L"FolderMenu", ARRAYSIZE(nid.szTip));
    // Fails when the taskbar is not there yet (start at logon); the
    // TaskbarCreated broadcast then gets us back here.
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) return;
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    g_trayShown = true;
}

void RemoveTrayIcon()
{
    if (!g_trayShown) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = MenuOwner();
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_trayShown = false;
}

void SyncTrayIcon()
{
    const bool want = GetSettings().trayIcon;
    if (want && !g_trayShown) AddTrayIcon();
    else if (!want && g_trayShown) RemoveTrayIcon();
}

// Messages of the menu owner window that belong to the resident.
bool OwnerHookProc(HWND, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result)
{
    if (msg == WM_APP_TRAY) {
        // NOTIFYICON_VERSION_4: the event is in LOWORD(lp), the anchor point in wp.
        const POINT pt{static_cast<short>(LOWORD(wp)), static_cast<short>(HIWORD(wp))};
        switch (LOWORD(lp)) {
        case NIN_SELECT:     // left click
        case NIN_KEYSELECT:  // Enter / Space
            g_pending.path = kMainMenu;
            g_pending.pt = pt;
            g_pending.flags = g_envTrace ? RF_TRACE : 0;
            g_pending.qpcMain = QpcNow();
            g_pending.startupUs = 0;
            g_hasPending = true;
            g_trayMenuPending = false;
            PostMessageW(g_ipc, WM_APP_SHOW, 0, 0);
            break;
        case WM_CONTEXTMENU:  // right click / Shift+F10
            g_trayMenuPending = true;
            g_trayPt = pt;
            PostMessageW(g_ipc, WM_APP_SHOW, 0, 0);
            break;
        }
        result = 0;
        return true;
    }
    if (g_taskbarCreated && msg == g_taskbarCreated) {
        // Explorer (re)started: every tray icon is gone and has to be added again.
        g_trayShown = false;
        SyncTrayIcon();
        result = 0;
        return true;
    }
    return false;
}

void ShowTrayMenu(POINT pt)
{
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kCmdOpen, L"Open menu");
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");
    SetMenuDefaultItem(menu, kCmdOpen, FALSE);
    const UINT cmd = ShowCommandMenu(menu, pt);
    DestroyMenu(menu);

    switch (cmd) {
    case kCmdOpen:
        g_pending.path = kMainMenu;
        g_pending.pt = pt;
        g_pending.flags = g_envTrace ? RF_TRACE : 0;
        g_pending.qpcMain = QpcNow();
        g_pending.startupUs = 0;
        g_hasPending = true;
        break;
    case kCmdSettings:
        StartSelf(L"/setup");
        break;
    case kCmdExit:
        PostMessageW(g_ipc, WM_CLOSE, 0, 0);
        break;
    }
}

// ---------------------------------------------------------------------- IPC

// Copies a validated request out of WM_COPYDATA. The menu is not shown from
// inside the handler: the stub is blocked in SendMessageTimeout until we return.
LRESULT OnCopyData(HWND hwnd, const COPYDATASTRUCT* cds)
{
    if (!cds || cds->dwData != kMagic || cds->cbData < sizeof(RequestHeader) || !cds->lpData) return 0;

    RequestHeader h;
    memcpy(&h, cds->lpData, sizeof(h));
    if (h.size != sizeof(RequestHeader) || h.pathChars < 2 || h.pathChars > kMaxPathChars) return 0;
    if (cds->cbData < sizeof(h) + static_cast<size_t>(h.pathChars) * sizeof(wchar_t)) return 0;

    const wchar_t* path = reinterpret_cast<const wchar_t*>(static_cast<const BYTE*>(cds->lpData) + sizeof(h));
    if (path[h.pathChars - 1] != 0) return 0;

    // Too old: the stub has given up (or is about to) and shows the menu itself.
    if (GetTickCount64() - h.tickMs > kStaleMs) return 0;

    g_pending.path.assign(path, h.pathChars - 1);
    g_pending.pt = h.pt;
    g_pending.flags = h.flags | (g_envTrace ? RF_TRACE : 0);
    g_pending.qpcMain = h.qpcMain;
    g_pending.startupUs = h.startupUs;
    g_hasPending = true;
    g_trayMenuPending = false;

    PostMessageW(hwnd, WM_APP_SHOW, 0, 0);
    return kAck;
}

// Shows whatever is waiting, newest wish first. Each call below blocks in a
// menu loop; requests that arrive meanwhile close that menu and are picked up
// by the next round.
void DrainPending()
{
    while (!MenuActive()) {
        if (g_trayMenuPending) {
            g_trayMenuPending = false;
            ShowTrayMenu(g_trayPt);
        } else if (g_hasPending) {
            const Request req = std::move(g_pending);
            g_hasPending = false;
            ShowFolderMenu(req);
        } else {
            break;
        }
    }
}

LRESULT CALLBACK IpcProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COPYDATA:
        return OnCopyData(hwnd, reinterpret_cast<const COPYDATASTRUCT*>(lp));
    case WM_APP_SHOW:
        // A request that arrives while a menu is open replaces it: close the
        // open menu; the DrainPending loop that owns it then shows the new one.
        if (MenuActive()) EndMenu();
        else DrainPending();
        return 0;
    case kMsgReload:  // the settings window saved the ini
        SyncTrayIcon();
        return 0;
    case WM_CLOSE:
        g_hasPending = false;
        g_trayMenuPending = false;
        if (MenuActive()) EndMenu();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int RunResident(HINSTANCE inst)
{
    const HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    // Don't pin whatever directory we were started from.
    wchar_t sysDir[MAX_PATH];
    if (GetSystemDirectoryW(sysDir, MAX_PATH)) SetCurrentDirectoryW(sysDir);

    g_inst = inst;
    g_envTrace = EnvFlag(L"FOLDERMENU_TRACE");

    int rc = 1;
    if (InitMenuHost(inst, true, nullptr, nullptr)) {
        WarmUp();

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = IpcProc;
        wc.hInstance = inst;
        wc.lpszClassName = kIpcClass;
        // Message-only: invisible, not enumerated, found by stubs via FindWindowEx(HWND_MESSAGE).
        if (RegisterClassExW(&wc)) {
            g_ipc = CreateWindowExW(0, kIpcClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
        }
        if (g_ipc) {
            g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
            SetOwnerHook(OwnerHookProc);
            SyncTrayIcon();

            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            rc = 0;
        }
    }

    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return rc;
}

}  // namespace fm
