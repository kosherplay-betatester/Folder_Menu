// The menu host: hidden owner window, menu construction, display and launching.
// Used by both the resident instance and the stub's fallback path.
#pragma once

#include "common.h"

namespace fm {

// Lets the resident handle its own messages (tray icon) on the owner window.
// Return true when the message was handled and `result` is set.
using OwnerHook = bool (*)(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result);

// Creates the hidden owner window. `onFirstShown` (optional) runs once the
// first menu is on screen. `appId` (optional) is this process's AppUserModelID.
bool InitMenuHost(HINSTANCE inst, bool resident, void (*onFirstShown)(), const wchar_t* appId);
void SetOwnerHook(OwnerHook hook);
HWND MenuOwner();

// Loads the shell DLLs and initializes COM up front (resident only).
void WarmUp();

// Shows the menu for req.path at req.pt and runs the chosen item. Blocks until
// the menu is dismissed. req.path == kMainMenu shows the folders from settings:
// one folder directly, several as one submenu each.
void ShowFolderMenu(const Request& req);

// Shows a plain command menu (the tray menu) with the same placement and
// foreground handling. Returns the chosen command ID, 0 if dismissed.
UINT ShowCommandMenu(HMENU menu, POINT pt);

bool MenuActive();

}  // namespace fm
