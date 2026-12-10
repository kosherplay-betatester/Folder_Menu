// Shared constants and the stub -> resident wire format.
#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace fm {

inline constexpr wchar_t kIpcClass[]   = L"FolderMenu.Resident.v1";
inline constexpr wchar_t kOwnerClass[] = L"FolderMenu.MenuOwner";
inline constexpr wchar_t kMutexName[]  = L"Local\\FolderMenu.Resident.v1";

inline constexpr ULONG_PTR kMagic = 0x464D4E55;  // 'FMNU', COPYDATASTRUCT::dwData
inline constexpr LRESULT   kAck   = 0x464D4F4B;  // resident accepted the request

// The stub gives up on the resident after this long and shows the menu itself.
inline constexpr UINT kStubTimeoutMs = 200;
// The resident drops requests older than this, so a request that the stub has
// already timed out on can never produce a second menu.
inline constexpr UINT kStaleMs = 150;

inline constexpr size_t kMaxPathChars = 32768;

// Request path that means "the main menu": the folders configured in settings.
inline constexpr wchar_t kMainMenu[] = L"*";

// Posted to the resident's IPC window by the settings window: re-read the ini.
inline constexpr UINT kMsgReload = WM_APP + 3;

enum RequestFlags : uint32_t {
    RF_TRACE     = 1,  // FOLDERMENU_TRACE=1: write timings to the trace log
    RF_AUTOCLOSE = 2,  // FOLDERMENU_AUTOCLOSE=1: close the menu once shown (benchmarks)
};

// WM_COPYDATA payload: this header followed by pathChars UTF-16 units (NUL included).
struct RequestHeader {
    uint32_t size;       // sizeof(RequestHeader), doubles as a version check
    uint32_t flags;      // RequestFlags
    POINT    pt;         // cursor position at click time (physical pixels)
    uint64_t tickMs;     // GetTickCount64() when sent
    int64_t  qpcMain;    // QPC at stub wWinMain entry (QPC is system-wide)
    int64_t  startupUs;  // process creation -> wWinMain entry, microseconds
    uint32_t pathChars;
    uint32_t reserved;
};

// A menu request, whether it arrived over IPC or is served by the stub itself.
struct Request {
    std::wstring path;
    POINT    pt{};
    uint32_t flags = 0;
    int64_t  qpcMain = 0;
    int64_t  startupUs = 0;
};

}  // namespace fm
