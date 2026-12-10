// Shell icons for menu items.
//
// Icons come from the system image list (Windows' shared icon cache) and are
// handed to the menu as 32-bit premultiplied-alpha bitmaps, which is what the
// themed menu renderer wants.
//
// The UI thread never calls into the shell for icons. It only looks in the
// caches; what is not cached yet is resolved by the one worker thread (the only
// thread that touches the image list) and delivered while the menu is open. In
// the resident instance the caches stay warm, so a repeat open has every icon
// in place before the menu is shown.
#pragma once

#include "common.h"

#include <vector>

namespace fm {

inline constexpr uint32_t kIconsDone = 0xFFFFFFFF;  // IconResult::itemId: batch finished

struct IconJob {
    uint32_t     itemId = 0;
    std::wstring path;  // full path; empty when the icon depends on the extension only
    std::wstring key;   // extension key; empty when the icon is per file
    DWORD        attrs = 0;
    uint64_t     write = 0;  // last-write time, validates the per-file cache
};

struct IconResult {
    uint32_t gen;
    uint32_t itemId;
    HBITMAP  bmp;  // owned by the icon cache, never by the receiver
};

// Starts the worker thread, which immediately begins loading the shell DLLs.
// With `prewarm` (resident) it also loads the generic icons right away. `appId`
// (optional) becomes the process's AppUserModelID.
void IconsStart(bool prewarm, const wchar_t* appId);
// `msg` is posted to `notify` whenever results are waiting.
void IconsSetNotify(HWND notify, UINT msg);

// Cached bitmap for an entry, or nullptr with `job` filled in (itemId excepted).
// With `name` == nullptr, `folder` is itself the item (always its own icon).
HBITMAP IconLookup(const std::wstring& folder, const wchar_t* name, int nameLen, DWORD attrs,
                   uint64_t write, int size, IconJob& job);
// Shown until the real icon arrives: the generic file/folder icon when it is
// known, otherwise a blank bitmap of the same size.
HBITMAP IconPlaceholder(int size, bool folder);

// One generation per menu. Begin/End drop all work and results of older ones.
uint32_t IconsBegin();
// Adds work for the current generation, ahead of what is still queued.
void IconsSubmit(uint32_t gen, int size, std::vector<IconJob>&& jobs);
void IconsEnd();
void IconsTakeResults(std::vector<IconResult>& out);

// Flush everything at the next IconsTrim (icon cache or associations changed).
void IconsRequestFlush();
// Bounds the caches. Only call while no menu is open: it deletes bitmaps.
void IconsTrim();

}  // namespace fm
