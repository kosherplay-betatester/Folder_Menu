// The settings window: create per-folder taskbar shortcuts, manage existing
// ones, start-at-logon toggle and the options stored in FolderMenu.ini.
// Runs in its own process (FolderMenu.exe with no arguments, or /setup).
#pragma once

#include "common.h"

namespace fm {

int RunSetup(HINSTANCE inst);

}  // namespace fm
