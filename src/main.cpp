// FolderMenu entry point.
//
//   FolderMenu.exe "C:\Some\Folder"   stub: hand the request to the resident
//                                     instance, or show the menu itself
//   FolderMenu.exe /menu              same, for the main menu (the folders
//                                     chosen in the settings window)
//   FolderMenu.exe                    start the resident (tray icon) and open
//   FolderMenu.exe /setup             the settings window
//   FolderMenu.exe /resident          stay loaded and serve requests
//   FolderMenu.exe /quit              stop the resident instance
//
// The stub path is deliberately tiny: it only touches kernel32/user32, so
// shell32, ole32 and friends (all delay-loaded) are never mapped into it.

#include "common.h"
#include "menu.h"
#include "resident.h"
#include "setup.h"
#include "trace.h"
#include "util.h"

#include <cstring>

namespace fm {

namespace {

wchar_t g_arg[kMaxPathChars];
wchar_t g_path[kMaxPathChars];
alignas(8) BYTE g_msg[sizeof(RequestHeader) + kMaxPathChars * sizeof(wchar_t)];

bool g_startResident;

// First argument of the command line. Quotes are taken literally (no backslash
// escaping), so "C:\" works and an unquoted path may contain spaces.
size_t ParseArg(const wchar_t* cmd)
{
    while (*cmd == L' ' || *cmd == L'\t') ++cmd;
    const wchar_t* end;
    if (*cmd == L'"') {
        ++cmd;
        end = wcschr(cmd, L'"');
        if (!end) end = cmd + wcslen(cmd);
    } else {
        end = cmd + wcslen(cmd);
        while (end > cmd && (end[-1] == L' ' || end[-1] == L'\t')) --end;
    }
    size_t n = static_cast<size_t>(end - cmd);
    if (n >= kMaxPathChars) n = kMaxPathChars - 1;
    memcpy(g_arg, cmd, n * sizeof(wchar_t));
    g_arg[n] = 0;
    return n;
}

bool IsSwitch(const wchar_t* name)
{
    return (g_arg[0] == L'/' || g_arg[0] == L'-') &&
           CompareStringOrdinal(g_arg + 1, -1, name, -1, TRUE) == CSTR_EQUAL;
}

void StartResidentOnce()
{
    if (!g_startResident) return;
    g_startResident = false;
    StartSelf(L"/resident");
}

int RunQuit()
{
    const HWND ipc = FindResident();
    if (!ipc) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(ipc, &pid);
    const HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    PostMessageW(ipc, WM_CLOSE, 0, 0);
    if (proc) {
        WaitForSingleObject(proc, 3000);  // so a build can overwrite the exe right away
        CloseHandle(proc);
    }
    return 0;
}

int RunStub(HINSTANCE inst, bool mainMenu, int64_t qpcMain, int64_t startupUs)
{
    size_t pathLen;
    if (mainMenu) {
        pathLen = wcslen(kMainMenu);
        memcpy(g_path, kMainMenu, (pathLen + 1) * sizeof(wchar_t));
    } else {
        pathLen = NormalizeFolderPath(g_arg, g_path, kMaxPathChars);
    }

    POINT pt;
    GetCursorPos(&pt);

    uint32_t flags = 0;
    if (EnvFlag(L"FOLDERMENU_TRACE")) flags |= RF_TRACE;
    if (EnvFlag(L"FOLDERMENU_AUTOCLOSE")) flags |= RF_AUTOCLOSE;

    const HWND ipc = FindResident();
    if (ipc) {
        DWORD pid = 0;
        GetWindowThreadProcessId(ipc, &pid);
        // We were just launched by the user's click, so we own the right to take
        // the foreground; pass it on so the resident's menu can dismiss properly.
        AllowSetForegroundWindow(pid);

        RequestHeader h{};
        h.size = sizeof(h);
        h.flags = flags;
        h.pt = pt;
        h.tickMs = GetTickCount64();
        h.qpcMain = qpcMain;
        h.startupUs = startupUs;
        h.pathChars = static_cast<uint32_t>(pathLen + 1);
        memcpy(g_msg, &h, sizeof(h));
        memcpy(g_msg + sizeof(h), g_path, (pathLen + 1) * sizeof(wchar_t));

        COPYDATASTRUCT cds;
        cds.dwData = kMagic;
        cds.cbData = static_cast<DWORD>(sizeof(h) + (pathLen + 1) * sizeof(wchar_t));
        cds.lpData = g_msg;

        DWORD_PTR result = 0;
        const LRESULT sent = SendMessageTimeoutW(ipc, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                                 SMTO_ABORTIFHUNG, kStubTimeoutMs, &result);
        if (sent && static_cast<LRESULT>(result) == kAck) {
            if (flags & RF_TRACE) {
                LogLine l;
                l.S(L"[stub]").Ms(L"startup", startupUs).Ms(L"sent", QpcToUs(QpcNow() - qpcMain))
                    .S(L" shell32=").N(GetModuleHandleW(L"shell32.dll") != nullptr)
                    .S(L" ole32=").N(GetModuleHandleW(L"ole32.dll") != nullptr)
                    .S(L" shlwapi=").N(GetModuleHandleW(L"shlwapi.dll") != nullptr)
                    .S(L" comctl32=").N(GetModuleHandleW(L"comctl32.dll") != nullptr);
                l.Commit();
            }
            return 0;
        }
        // Resident hung, crashed mid-request, or refused: fall through.
    }

    // Fallback: no usable resident. Show the menu from this process, and get a
    // resident going for next time as soon as the menu is on screen. (If one
    // exists but is hung, starting another would be a no-op, so don't.)
    g_startResident = !ipc && !EnvFlag(L"FOLDERMENU_NORESIDENT");

    Request req;
    req.path.assign(g_path, pathLen);
    req.pt = pt;
    req.flags = flags;
    req.qpcMain = qpcMain;
    req.startupUs = startupUs;

    // Same identity as the pinned shortcut that started us (set on the icon
    // worker thread, so shell32 stays off this one).
    wchar_t appId[kAppIdChars];
    AppIdForFolder(g_path, appId);

    if (!InitMenuHost(inst, false, StartResidentOnce, appId)) return 1;
    ShowFolderMenu(req);
    StartResidentOnce();  // in case no menu was shown (missing folder)

    // Leave without running DLL detach code: the icon worker may be in the
    // middle of a shell call, and there is nothing here that needs flushing.
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

}  // namespace

}  // namespace fm

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int)
{
    using namespace fm;

    // Process creation -> here, for the click-to-menu measurement.
    const int64_t qpcMain = QpcNow();
    FILETIME now, created, exited, kernel, user;
    GetSystemTimePreciseAsFileTime(&now);
    int64_t startupUs = 0;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        const int64_t a = (static_cast<int64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
        const int64_t b = (static_cast<int64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
        startupUs = (a - b) / 10;
    }

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    if (ParseArg(cmdLine) == 0 || IsSwitch(L"setup")) {
        // Started by hand: make sure the resident (and its tray icon) is
        // running, then open the settings window.
        if (!FindResident()) StartSelf(L"/resident");
        return RunSetup(inst);
    }
    if (IsSwitch(L"help") || IsSwitch(L"?")) {
        MessageBoxW(nullptr,
                    L"FolderMenu.exe\t\t\topen the settings window\n"
                    L"FolderMenu.exe /menu\t\tshow the main menu\n"
                    L"FolderMenu.exe \"C:\\Some\\Folder\"\tshow that folder as a menu\n"
                    L"FolderMenu.exe /resident\t\tstay loaded for instant menus\n"
                    L"FolderMenu.exe /quit\t\tstop the resident instance",
                    L"FolderMenu", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    if (IsSwitch(L"resident")) return RunResident(inst);
    if (IsSwitch(L"quit")) return RunQuit();
    return RunStub(inst, IsSwitch(L"menu"), qpcMain, startupUs);
}
