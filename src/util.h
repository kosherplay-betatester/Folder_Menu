// Small helpers shared by the stub, the resident and the setup window.
// Nothing here touches shell32/ole32, so the stub can use all of it.
#pragma once

#include "common.h"

namespace fm {

inline constexpr size_t kAppIdChars = 40;

// The resident's message-only IPC window, or nullptr.
HWND FindResident();

// Full path of this exe.
bool ExePath(wchar_t* out, DWORD cap);

// Starts another instance of this exe with the given arguments (no busy cursor).
bool StartSelf(const wchar_t* args);

// Absolute path without a trailing separator (a drive root keeps its own).
// Returns the length. Stub and setup must agree on this: the taskbar identity
// of a folder is derived from the normalized string.
size_t NormalizeFolderPath(const wchar_t* in, wchar_t* out, size_t cap);

// Deterministic AppUserModelID for a folder: "FolderMenu.F" + 16 hex digits of
// a hash of the (ASCII-lowercased) normalized path. A shortcut carrying this
// ID gets its own taskbar button instead of being grouped with the others.
void AppIdForFolder(const wchar_t* normalizedPath, wchar_t out[kAppIdChars]);

}  // namespace fm
