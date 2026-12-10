#include "icons.h"

#include "listing.h"

#include <commctrl.h>
#include <commoncontrols.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <string_view>
#include <unordered_map>
#include <initializer_list>
#include <utility>

namespace fm {

namespace {

constexpr size_t kMaxBitmaps = 4000;    // GDI handles; the process limit is 10000
constexpr size_t kMaxPathIcons = 20000;
constexpr std::wstring_view kDirKey = L"<dir>";
constexpr std::wstring_view kNoExtKey = L".";

struct SvHash {
    using is_transparent = void;
    size_t operator()(std::wstring_view s) const noexcept { return std::hash<std::wstring_view>{}(s); }
};
struct PathIcon {
    uint64_t write;
    int      index;
};
using ExtMap = std::unordered_map<std::wstring, int, SvHash, std::equal_to<>>;
using PathMap = std::unordered_map<std::wstring, PathIcon, SvHash, std::equal_to<>>;

struct State {
    SRWLOCK            lock = SRWLOCK_INIT;
    CONDITION_VARIABLE wake = CONDITION_VARIABLE_INIT;

    // Caches (system image list indices, and rendered bitmaps per index+size).
    ExtMap  ext;
    PathMap paths;
    std::unordered_map<uint64_t, HBITMAP> bitmaps;
    bool flush = false;

    // Work for the current menu.
    std::vector<IconJob>    queue;
    size_t                  next = 0;
    uint32_t                gen = 0;
    int                     size = 0;
    std::vector<IconResult> results;
    bool                    notifyPending = false;
    HWND                    notify = nullptr;
    UINT                    msg = 0;

    // System image lists, smallest first. Touched by the worker thread only:
    // initializing the shell's image list from two threads at once breaks it.
    IImageList* lists[4] = {};
    int         listSize[4] = {};
    bool        listsReady = false;

    bool   prewarm = false;  // worker should (re)load the generic icons
    wchar_t appId[64] = {};  // AppUserModelID for this process, if any
    HANDLE thread = nullptr;
} s;

uint64_t BitmapKey(int index, int size)
{
    return (static_cast<uint64_t>(static_cast<uint32_t>(size)) << 32) | static_cast<uint32_t>(index);
}

// Worker thread only.
void EnsureLists()
{
    if (s.listsReady) return;
    static const int ids[4] = {SHIL_SMALL, SHIL_LARGE, SHIL_EXTRALARGE, SHIL_JUMBO};
    for (int i = 0; i < 4; ++i) {
        if (SUCCEEDED(SHGetImageList(ids[i], IID_PPV_ARGS(&s.lists[i]))) && s.lists[i]) {
            int cx = 0, cy = 0;
            s.lists[i]->GetIconSize(&cx, &cy);
            s.listSize[i] = cx;
        }
    }
    s.listsReady = true;
}

// 32-bit premultiplied ARGB bitmap of the icon, scaled to size x size.
HBITMAP IconToBitmap(HICON icon, int size)
{
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    uint32_t* bits = nullptr;
    const HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!bmp) return nullptr;
    const HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        DeleteObject(bmp);
        return nullptr;
    }
    const HGDIOBJ old = SelectObject(dc, bmp);

    // Onto transparent black, an alpha icon comes out exactly premultiplied.
    DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
    GdiFlush();

    const int n = size * size;
    bool anyAlpha = false;
    for (int i = 0; i < n; ++i) {
        if (bits[i] >> 24) {
            anyAlpha = true;
            break;
        }
    }
    if (!anyAlpha) {
        // Old icon with a 1-bit mask and no alpha channel. Draw it again on
        // white: pixels that match on both backgrounds are the opaque ones.
        uint32_t* white = nullptr;
        const HBITMAP wb = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&white), nullptr, 0);
        if (wb) {
            SelectObject(dc, wb);
            for (int i = 0; i < n; ++i) white[i] = 0x00FFFFFF;
            DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
            GdiFlush();
            for (int i = 0; i < n; ++i) {
                bits[i] = ((bits[i] ^ white[i]) & 0x00FFFFFF) ? 0 : (bits[i] | 0xFF000000);
            }
            SelectObject(dc, bmp);
            DeleteObject(wb);
        }
    }

    SelectObject(dc, old);
    DeleteDC(dc);

    // Nothing visible at all: report failure so the caller can use a generic icon.
    bool anyPixel = false;
    for (int i = 0; i < n; ++i) {
        if (bits[i] >> 24) {
            anyPixel = true;
            break;
        }
    }
    if (!anyPixel) {
        DeleteObject(bmp);
        return nullptr;
    }
    return bmp;
}

// Worker thread only.
HBITMAP RenderIndex(int index, int size)
{
    // Smallest list that is at least the wanted size; the largest otherwise.
    IImageList* list = nullptr;
    for (int i = 0; i < 4; ++i) {
        if (!s.lists[i]) continue;
        list = s.lists[i];
        if (s.listSize[i] >= size) break;
    }
    if (!list) return nullptr;

    HICON icon = nullptr;
    if (FAILED(list->GetIcon(index, ILD_TRANSPARENT, &icon)) || !icon) return nullptr;
    const HBITMAP bmp = IconToBitmap(icon, size);
    DestroyIcon(icon);
    return bmp;
}

HBITMAP FindBitmap(int index, int size)
{
    HBITMAP bmp = nullptr;
    AcquireSRWLockShared(&s.lock);
    const auto it = s.bitmaps.find(BitmapKey(index, size));
    if (it != s.bitmaps.end()) bmp = it->second;
    ReleaseSRWLockShared(&s.lock);
    return bmp;
}

// `fresh` becomes the cached bitmap for the key unless one is already there.
HBITMAP StoreBitmap(int index, int size, HBITMAP fresh)
{
    if (!fresh) return nullptr;
    AcquireSRWLockExclusive(&s.lock);
    const auto [it, inserted] = s.bitmaps.try_emplace(BitmapKey(index, size), fresh);
    const HBITMAP bmp = it->second;
    ReleaseSRWLockExclusive(&s.lock);
    if (!inserted) DeleteObject(fresh);
    return bmp;
}

// Cached bitmap, rendered on demand. Worker thread only.
HBITMAP BitmapFor(int index, int size)
{
    if (const HBITMAP bmp = FindBitmap(index, size)) return bmp;
    return StoreBitmap(index, size, RenderIndex(index, size));
}

HBITMAP BlankBitmap(int size)
{
    if (const HBITMAP bmp = FindBitmap(-1, size)) return bmp;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    return StoreBitmap(-1, size, CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0));
}

// Extension key if the icon depends only on the extension (or on being a plain
// folder); an empty view if it has to be read from the item itself.
std::wstring_view ExtKey(const wchar_t* name, int len, DWORD attrs, wchar_t* buf, int cap)
{
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        // Read-only/system marks a folder customized through desktop.ini.
        return (attrs & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)) ? std::wstring_view{} : kDirKey;
    }
    int dot = -1;
    for (int i = len - 1; i > 0; --i) {
        if (name[i] == L'.') {
            dot = i;
            break;
        }
    }
    if (dot < 0 || dot == len - 1) return kNoExtKey;
    const int n = len - dot;
    if (n >= cap) return {};
    for (int i = 0; i < n; ++i) {
        const wchar_t c = name[dot + i];
        buf[i] = (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c;
    }
    const std::wstring_view ext(buf, static_cast<size_t>(n));
    static constexpr std::wstring_view perFile[] = {L".exe", L".lnk", L".ico", L".url", L".cpl",
                                                    L".msc", L".scr", L".cur", L".ani"};
    for (const auto& p : perFile) {
        if (ext == p) return {};
    }
    return ext;
}

int LookupExt(std::wstring_view key)
{
    int index = -1;
    AcquireSRWLockShared(&s.lock);
    const auto it = s.ext.find(key);
    if (it != s.ext.end()) index = it->second;
    ReleaseSRWLockShared(&s.lock);
    return index;
}

int LookupPath(const std::wstring& path, uint64_t write)
{
    int index = -1;
    AcquireSRWLockShared(&s.lock);
    const auto it = s.paths.find(path);
    if (it != s.paths.end() && it->second.write == write) index = it->second.index;
    ReleaseSRWLockShared(&s.lock);
    return index;
}

// System image list index by type alone: no disk access.
int ResolveExt(std::wstring_view key)
{
    int index = LookupExt(key);
    if (index >= 0) return index;

    std::wstring name = L"x";
    DWORD attrs = FILE_ATTRIBUTE_NORMAL;
    if (key == kDirKey) attrs = FILE_ATTRIBUTE_DIRECTORY;
    else if (key != kNoExtKey) name.append(key);

    SHFILEINFOW sfi{};
    if (!SHGetFileInfoW(name.c_str(), attrs, &sfi, sizeof(sfi),
                        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
        return -1;
    }
    index = sfi.iIcon;

    AcquireSRWLockExclusive(&s.lock);
    s.ext.try_emplace(std::wstring(key), index);
    ReleaseSRWLockExclusive(&s.lock);
    return index;
}

// The item's own icon (.exe, shortcut target, customized folder...). Slow:
// reads the file, and for shortcuts possibly the target.
int ResolvePath(const IconJob& job)
{
    int index = LookupPath(job.path, job.write);
    if (index >= 0) return index;

    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(job.path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_SMALLICON)) {
        index = sfi.iIcon;
    } else {
        index = ResolveExt((job.attrs & FILE_ATTRIBUTE_DIRECTORY) ? kDirKey : kNoExtKey);
    }
    if (index < 0) return -1;

    AcquireSRWLockExclusive(&s.lock);
    if (s.paths.size() >= kMaxPathIcons) s.paths.clear();
    s.paths.insert_or_assign(job.path, PathIcon{job.write, index});
    ReleaseSRWLockExclusive(&s.lock);
    return index;
}

// Remembers that an item (or a whole extension) has to use a generic icon,
// so the failed lookup is not repeated on every open.
void StoreSubstitute(const IconJob& job, int index)
{
    AcquireSRWLockExclusive(&s.lock);
    if (!job.key.empty()) s.ext.insert_or_assign(job.key, index);
    else s.paths.insert_or_assign(job.path, PathIcon{job.write, index});
    ReleaseSRWLockExclusive(&s.lock);
}

// Generic file/folder icons (the placeholders), plus one real per-file lookup
// so the shell's icon extraction code is loaded before the first click.
void Prewarm()
{
    const int size = GetSystemMetrics(SM_CXSMICON);
    for (const std::wstring_view key : {kDirKey, kNoExtKey}) {
        const int index = ResolveExt(key);
        if (index >= 0) BitmapFor(index, size);
    }
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n && n < MAX_PATH) {
        SHFILEINFOW sfi{};
        SHGetFileInfoW(exe, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    }
}

DWORD WINAPI Worker(void*)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    // Done here so the menu thread does not have to wait for shell32 to load.
    if (s.appId[0]) SetCurrentProcessExplicitAppUserModelID(s.appId);
    EnsureLists();

    for (;;) {
        AcquireSRWLockExclusive(&s.lock);
        while (s.next >= s.queue.size() && !s.prewarm) SleepConditionVariableSRW(&s.wake, &s.lock, INFINITE, 0);
        if (s.next >= s.queue.size()) {  // idle: do the prewarm that was asked for
            s.prewarm = false;
            ReleaseSRWLockExclusive(&s.lock);
            Prewarm();
            continue;
        }
        const IconJob job = std::move(s.queue[s.next++]);
        const uint32_t gen = s.gen;
        const int size = s.size;
        const bool last = s.next >= s.queue.size();
        ReleaseSRWLockExclusive(&s.lock);

        int index = job.key.empty() ? ResolvePath(job) : ResolveExt(job.key);
        HBITMAP bmp = index >= 0 ? BitmapFor(index, size) : nullptr;
        if (!bmp) {
            // No usable icon of its own: show the generic one, like Explorer.
            index = ResolveExt((job.attrs & FILE_ATTRIBUTE_DIRECTORY) ? kDirKey : kNoExtKey);
            if (index >= 0) {
                bmp = BitmapFor(index, size);
                StoreSubstitute(job, index);
            }
        }

        HWND notify = nullptr;
        UINT msg = 0;
        AcquireSRWLockExclusive(&s.lock);
        if (gen == s.gen) {  // the menu this was for is still open
            if (bmp) s.results.push_back({gen, job.itemId, bmp});
            if (last) s.results.push_back({gen, kIconsDone, nullptr});
            if (!s.results.empty() && !s.notifyPending) {
                s.notifyPending = true;
                notify = s.notify;
                msg = s.msg;
            }
        }
        ReleaseSRWLockExclusive(&s.lock);
        if (notify) PostMessageW(notify, msg, 0, 0);
    }
}

}  // namespace

void IconsStart(bool prewarm, const wchar_t* appId)
{
    if (s.thread) return;
    s.prewarm = prewarm;
    if (appId) lstrcpynW(s.appId, appId, ARRAYSIZE(s.appId));
    s.thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
}

void IconsSetNotify(HWND notify, UINT msg)
{
    AcquireSRWLockExclusive(&s.lock);
    s.notify = notify;
    s.msg = msg;
    ReleaseSRWLockExclusive(&s.lock);
}

HBITMAP IconLookup(const std::wstring& folder, const wchar_t* name, int nameLen, DWORD attrs,
                   uint64_t write, int size, IconJob& job)
{
    wchar_t buf[32];
    const std::wstring_view key = name ? ExtKey(name, nameLen, attrs, buf, ARRAYSIZE(buf)) : std::wstring_view{};

    int index;
    if (!key.empty()) {
        index = LookupExt(key);
    } else {
        job.path = name ? JoinPath(folder, name) : folder;
        index = LookupPath(job.path, write);
    }
    if (index >= 0) {
        if (const HBITMAP bmp = FindBitmap(index, size)) return bmp;
    }

    job.key.assign(key);
    job.attrs = attrs;
    job.write = write;
    return nullptr;
}

HBITMAP IconPlaceholder(int size, bool folder)
{
    const int index = LookupExt(folder ? kDirKey : kNoExtKey);
    if (index >= 0) {
        if (const HBITMAP bmp = FindBitmap(index, size)) return bmp;
    }
    return BlankBitmap(size);
}

uint32_t IconsBegin()
{
    AcquireSRWLockExclusive(&s.lock);
    const uint32_t gen = ++s.gen;
    s.queue.clear();
    s.next = 0;
    s.results.clear();
    ReleaseSRWLockExclusive(&s.lock);
    return gen;
}

void IconsSubmit(uint32_t gen, int size, std::vector<IconJob>&& jobs)
{
    if (jobs.empty()) return;
    AcquireSRWLockExclusive(&s.lock);
    if (gen == s.gen) {
        // A submenu that was just opened goes in front of what is left of the
        // menus opened before it.
        jobs.insert(jobs.end(), std::make_move_iterator(s.queue.begin() + static_cast<ptrdiff_t>(s.next)),
                    std::make_move_iterator(s.queue.end()));
        s.queue = std::move(jobs);
        s.next = 0;
        s.size = size;
    }
    ReleaseSRWLockExclusive(&s.lock);
    WakeConditionVariable(&s.wake);
}

void IconsEnd()
{
    IconsBegin();  // a new generation with nothing in it
}

void IconsTakeResults(std::vector<IconResult>& out)
{
    AcquireSRWLockExclusive(&s.lock);
    out.insert(out.end(), s.results.begin(), s.results.end());
    s.results.clear();
    s.notifyPending = false;
    ReleaseSRWLockExclusive(&s.lock);
}

void IconsRequestFlush()
{
    AcquireSRWLockExclusive(&s.lock);
    s.flush = true;
    ReleaseSRWLockExclusive(&s.lock);
}

void IconsTrim()
{
    AcquireSRWLockExclusive(&s.lock);
    if (s.flush || s.bitmaps.size() > kMaxBitmaps) {
        for (const auto& kv : s.bitmaps) DeleteObject(kv.second);
        s.bitmaps.clear();
    }
    if (s.flush) {
        s.ext.clear();
        s.paths.clear();
        s.flush = false;
        s.prewarm = true;  // get the generic placeholders back
    }
    const bool wake = s.prewarm;
    ReleaseSRWLockExclusive(&s.lock);
    if (wake) WakeConditionVariable(&s.wake);
}

}  // namespace fm
