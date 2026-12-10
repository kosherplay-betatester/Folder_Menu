#include "listing.h"

#include <shlwapi.h>

#include <algorithm>

namespace fm {

namespace {

// Paths near MAX_PATH get the \\?\ prefix so enumeration works regardless of
// the system's long-path policy.
std::wstring ApiPath(const std::wstring& path)
{
    if (path.size() < 240 || path.compare(0, 4, L"\\\\?\\") == 0) return path;
    if (path.compare(0, 2, L"\\\\") == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

}  // namespace

std::wstring JoinPath(const std::wstring& folder, const wchar_t* name)
{
    std::wstring out;
    out.reserve(folder.size() + 1 + wcslen(name));
    out = folder;
    if (!out.empty() && out.back() != L'\\') out += L'\\';
    out += name;
    return out;
}

bool EnumerateFolder(const std::wstring& folder, const Settings& s, Listing& out)
{
    out.names.clear();
    out.entries.clear();
    out.total = 0;
    out.error = ERROR_SUCCESS;

    const std::wstring pattern = JoinPath(ApiPath(folder), L"*");

    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch,
                                      nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        // An empty drive root has no "." entry and reports "file not found".
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_NO_MORE_FILES) return true;
        out.error = e;
        return false;
    }

    out.names.reserve(16 * 1024);
    out.entries.reserve(512);

    // Like Explorer: "hidden" decides. System-only items (e.g. folders with a
    // custom icon) stay visible; protected OS files are hidden+system.
    const DWORD hideMask = s.showHidden ? 0 : FILE_ATTRIBUTE_HIDDEN;

    do {
        const wchar_t* n = fd.cFileName;
        if (n[0] == L'.' && (n[1] == 0 || (n[1] == L'.' && n[2] == 0))) continue;
        if (fd.dwFileAttributes & hideMask) continue;

        const size_t len = wcslen(n);
        Entry e;
        e.nameOff = static_cast<uint32_t>(out.names.size());
        e.nameLen = static_cast<uint16_t>(len);
        e.attrs = fd.dwFileAttributes;
        e.write = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                  fd.ftLastWriteTime.dwLowDateTime;
        out.names.insert(out.names.end(), n, n + len + 1);
        out.entries.push_back(e);
    } while (FindNextFileW(h, &fd));

    const DWORD e = GetLastError();
    FindClose(h);
    if (e != ERROR_NO_MORE_FILES) out.error = e;  // partial listing, e.g. network drop

    out.total = static_cast<uint32_t>(out.entries.size());
    return true;
}

void SortListing(Listing& listing, const Settings& s, size_t cap)
{
    const wchar_t* base = listing.names.data();
    const bool foldersFirst = s.foldersFirst;
    const auto less = [base, foldersFirst](const Entry& a, const Entry& b) {
        if (foldersFirst && a.IsDir() != b.IsDir()) return a.IsDir();
        return StrCmpLogicalW(base + a.nameOff, base + b.nameOff) < 0;
    };

    auto& v = listing.entries;
    if (v.size() > cap) {
        // Only the visible part needs to be in order: far fewer comparisons
        // than a full sort when a huge folder is capped.
        std::partial_sort(v.begin(), v.begin() + static_cast<ptrdiff_t>(cap), v.end(), less);
        v.resize(cap);
    } else {
        std::sort(v.begin(), v.end(), less);
    }
}

}  // namespace fm
