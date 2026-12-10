// Timing helpers and the FOLDERMENU_TRACE log (%TEMP%\FolderMenu.trace.log).
#pragma once

#include "common.h"

namespace fm {

int64_t QpcNow();
int64_t QpcToUs(int64_t qpcDelta);

// True when the environment variable is set to anything but "0".
bool EnvFlag(const wchar_t* name);

// Builds one log line without the CRT's printf machinery.
class LogLine {
public:
    LogLine& S(const wchar_t* s);
    LogLine& N(int64_t v);
    // Appends " label=12.345" (milliseconds, from microseconds).
    LogLine& Ms(const wchar_t* label, int64_t us);
    // Prefixes a timestamp and appends the line to the trace log.
    void Commit();

private:
    static constexpr int kCap = 1536;
    wchar_t buf_[kCap];
    int len_ = 0;
};

}  // namespace fm
