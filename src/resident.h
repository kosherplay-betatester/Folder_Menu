// The resident instance: stays loaded and serves menu requests from stubs.
#pragma once

#include "common.h"

namespace fm {

// Runs until asked to quit. Returns immediately if a resident already exists.
int RunResident(HINSTANCE inst);

}  // namespace fm
