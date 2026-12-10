#include "util.h"

#include <cstring>

namespace fm {

HWND FindResident()
{
    return FindWindowExW(HWND_MESSAGE, nullptr, kIpcClass, nullptr);
}

bool ExePath(wchar_t* out, DWORD cap)
{
    const DWORD n = GetModuleFileNameW(nullptr, out, cap);
    return n && n < cap;
}

bool StartSelf(const wchar_t* args)
{
    wchar_t exe[MAX_PATH];
    if (!ExePath(exe, MAX_PATH)) return false;

    wchar_t cmd[MAX_PATH + 64];
    wsprintfW(cmd, L"\"%s\" %s", exe, args);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;  // no "app starting" cursor
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

size_t NormalizeFolderPath(const wchar_t* in, wchar_t* out, size_t cap)
{
    DWORD n = GetFullPathNameW(in, static_cast<DWORD>(cap), out, nullptr);
    if (!n || n >= cap) {
        n = static_cast<DWORD>(wcslen(in));
        if (n >= cap) n = static_cast<DWORD>(cap - 1);
        memcpy(out, in, n * sizeof(wchar_t));
        out[n] = 0;
    }
    while (n > 3 && out[n - 1] == L'\\') out[--n] = 0;
    return n;
}

void AppIdForFolder(const wchar_t* normalizedPath, wchar_t out[kAppIdChars])
{
    uint64_t h = 14695981039346656037ull;  // FNV-1a, 64 bit
    for (const wchar_t* p = normalizedPath; *p; ++p) {
        wchar_t c = *p;
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + 32);
        h = (h ^ (c & 0xFF)) * 1099511628211ull;
        h = (h ^ (c >> 8)) * 1099511628211ull;
    }
    static const wchar_t prefix[] = L"FolderMenu.F";
    static const wchar_t hex[] = L"0123456789ABCDEF";
    int o = 0;
    for (const wchar_t* p = prefix; *p; ++p) out[o++] = *p;
    for (int shift = 60; shift >= 0; shift -= 4) out[o++] = hex[(h >> shift) & 0xF];
    out[o] = 0;
}

}  // namespace fm
