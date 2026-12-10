#include "settings.h"

#include <string>

namespace fm {

namespace {

constexpr wchar_t kSection[] = L"Settings";
constexpr wchar_t kFolders[] = L"Folders";
constexpr UINT kMaxFolders = 64;

Settings g_settings;
wchar_t  g_iniPath[MAX_PATH + 16];
FILETIME g_iniTime;   // last-write time of the ini the settings were read from
bool     g_fromFile;  // g_settings currently reflects an ini file

bool IniPath()
{
    if (g_iniPath[0]) return true;
    const DWORD n = GetModuleFileNameW(nullptr, g_iniPath, MAX_PATH);
    if (!n || n >= MAX_PATH) {
        g_iniPath[0] = 0;
        return false;
    }
    wchar_t* dot = nullptr;
    for (wchar_t* p = g_iniPath; *p; ++p) {
        if (*p == L'.') dot = p;
        else if (*p == L'\\') dot = nullptr;
    }
    lstrcpyW(dot ? dot : g_iniPath + n, L".ini");
    return true;
}

bool ReadBool(const wchar_t* key, bool def)
{
    return GetPrivateProfileIntW(kSection, key, def, g_iniPath) != 0;
}

bool WriteInt(const wchar_t* section, const wchar_t* key, UINT value)
{
    wchar_t buf[16];
    wsprintfW(buf, L"%u", value);
    return WritePrivateProfileStringW(section, key, buf, g_iniPath) != 0;
}

// The profile API creates a new ini in the ANSI code page, which cannot hold
// folder names in other scripts; a file that starts with a UTF-16 BOM is read
// and written as UTF-16. So: create the file with a BOM, or convert an
// existing (hand-written) ANSI / UTF-8 one.
void EnsureUnicodeIni()
{
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, g_iniPath);  // nothing cached while we rewrite

    std::wstring text;
    HANDLE h = CreateFileW(g_iniPath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(h, &size) || size.QuadPart > (1 << 20)) {
            CloseHandle(h);
            return;
        }
        std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
        DWORD got = 0;
        const BOOL read = ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
        CloseHandle(h);
        if (!read) return;
        const auto* b = reinterpret_cast<const BYTE*>(bytes.data());
        if (got >= 2 && b[0] == 0xFF && b[1] == 0xFE) return;  // already UTF-16
        const bool utf8 = got >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF;
        const char* src = bytes.data() + (utf8 ? 3 : 0);
        const int srcLen = static_cast<int>(got) - (utf8 ? 3 : 0);
        if (srcLen > 0) {
            const UINT cp = utf8 ? CP_UTF8 : CP_ACP;
            const int n = MultiByteToWideChar(cp, 0, src, srcLen, nullptr, 0);
            text.resize(static_cast<size_t>(n));
            MultiByteToWideChar(cp, 0, src, srcLen, text.data(), n);
        }
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        return;
    }

    h = CreateFileW(g_iniPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const wchar_t bom = 0xFEFF;
    DWORD written;
    WriteFile(h, &bom, sizeof(bom), &written, nullptr);
    if (!text.empty()) WriteFile(h, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(h);
}

}  // namespace

const Settings& GetSettings()
{
    if (!IniPath()) return g_settings;

    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(g_iniPath, GetFileExInfoStandard, &fad)) {
        if (g_fromFile) {  // ini was deleted: back to defaults
            g_settings = Settings{};
            g_fromFile = false;
        }
        return g_settings;
    }
    if (g_fromFile && CompareFileTime(&fad.ftLastWriteTime, &g_iniTime) == 0) return g_settings;

    const Settings d;
    g_settings.showHidden = ReadBool(L"ShowHidden", d.showHidden);
    g_settings.foldersFirst = ReadBool(L"FoldersFirst", d.foldersFirst);
    g_settings.showExtensions = ReadBool(L"ShowExtensions", d.showExtensions);
    g_settings.trayIcon = ReadBool(L"TrayIcon", d.trayIcon);
    UINT maxItems = GetPrivateProfileIntW(kSection, L"MaxItems", static_cast<INT>(d.maxItems), g_iniPath);
    if (maxItems < 1) maxItems = 1;
    if (maxItems > 10000) maxItems = 10000;
    g_settings.maxItems = maxItems;

    g_settings.folders.clear();
    UINT count = GetPrivateProfileIntW(kFolders, L"Count", 0, g_iniPath);
    if (count > kMaxFolders) count = kMaxFolders;
    static wchar_t path[2048];
    for (UINT i = 1; i <= count; ++i) {
        wchar_t key[16];
        wsprintfW(key, L"%u", i);
        if (GetPrivateProfileStringW(kFolders, key, L"", path, ARRAYSIZE(path), g_iniPath) > 0) {
            g_settings.folders.emplace_back(path);
        }
    }

    g_iniTime = fad.ftLastWriteTime;
    g_fromFile = true;
    return g_settings;
}

bool SaveSettings(const Settings& s)
{
    if (!IniPath()) return false;
    EnsureUnicodeIni();

    bool ok = WriteInt(kSection, L"ShowHidden", s.showHidden);
    ok = WriteInt(kSection, L"MaxItems", s.maxItems) && ok;
    ok = WriteInt(kSection, L"FoldersFirst", s.foldersFirst) && ok;
    ok = WriteInt(kSection, L"ShowExtensions", s.showExtensions) && ok;
    ok = WriteInt(kSection, L"TrayIcon", s.trayIcon) && ok;

    WritePrivateProfileStringW(kFolders, nullptr, nullptr, g_iniPath);  // drop the old list
    const UINT count = static_cast<UINT>(s.folders.size() < kMaxFolders ? s.folders.size() : kMaxFolders);
    ok = WriteInt(kFolders, L"Count", count) && ok;
    for (UINT i = 0; i < count; ++i) {
        wchar_t key[16];
        wsprintfW(key, L"%u", i + 1);
        ok = WritePrivateProfileStringW(kFolders, key, s.folders[i].c_str(), g_iniPath) != 0 && ok;
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, g_iniPath);  // flush the ini cache

    g_fromFile = false;  // force a re-read on the next GetSettings()
    return ok;
}

}  // namespace fm
