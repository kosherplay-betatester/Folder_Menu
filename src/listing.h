// Folder enumeration (FindFirstFileExW) and sorting.
#pragma once

#include "common.h"
#include "settings.h"

#include <vector>

namespace fm {

struct Entry {
    uint32_t nameOff;  // offset into Listing::names
    uint16_t nameLen;  // without the NUL
    DWORD    attrs;    // FILE_ATTRIBUTE_*
    uint64_t write;    // last-write time (FILETIME), validates cached icons

    bool IsDir() const { return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0; }
};

struct Listing {
    std::vector<wchar_t> names;    // all names back to back, NUL-terminated
    std::vector<Entry>   entries;  // after SortListing: sorted and capped
    uint32_t total = 0;            // entries that matched before the cap
    DWORD    error = ERROR_SUCCESS;

    const wchar_t* Name(const Entry& e) const { return names.data() + e.nameOff; }
};

// Fills `out` unsorted. Returns false (with out.error set) when the folder could
// not be opened at all; an empty folder is success.
bool EnumerateFolder(const std::wstring& folder, const Settings& s, Listing& out);

// Folders first (optional), then natural order. Keeps only the first `cap`
// entries, without fully sorting the ones that are cut off.
void SortListing(Listing& listing, const Settings& s, size_t cap);

// folder + '\' + name, without doubling the separator of a drive root.
std::wstring JoinPath(const std::wstring& folder, const wchar_t* name);

}  // namespace fm
