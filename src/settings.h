// FolderMenu.ini next to the exe (optional; written by the settings window).
//
//   [Settings]
//   ShowHidden=0
//   MaxItems=500
//   FoldersFirst=1
//   ShowExtensions=1
//   TrayIcon=1
//
//   [Folders]          ; the folders of the main menu, in order
//   Count=2
//   1=C:\Tools
//   2=D:\Projects
#pragma once

#include "common.h"

#include <vector>

namespace fm {

struct Settings {
    bool     showHidden = false;
    uint32_t maxItems = 500;
    bool     foldersFirst = true;
    bool     showExtensions = true;
    bool     trayIcon = true;
    std::vector<std::wstring> folders;  // main menu: one = its contents, several = one submenu each
};

// Returns the current settings; re-reads the ini only when its timestamp changed,
// so the resident picks up edits without a restart.
const Settings& GetSettings();

// Writes the ini. False if the file cannot be written.
bool SaveSettings(const Settings& s);

}  // namespace fm
