#include "trace.h"

namespace fm {

int64_t QpcNow()
{
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

int64_t QpcToUs(int64_t qpcDelta)
{
    static int64_t freq = 0;
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
    }
    return qpcDelta * 1000000 / freq;
}

bool EnvFlag(const wchar_t* name)
{
    wchar_t v[8];
    const DWORD n = GetEnvironmentVariableW(name, v, ARRAYSIZE(v));
    return n > 0 && n < ARRAYSIZE(v) && v[0] != L'0';
}

LogLine& LogLine::S(const wchar_t* s)
{
    while (*s && len_ < kCap - 1) buf_[len_++] = *s++;
    return *this;
}

LogLine& LogLine::N(int64_t v)
{
    wchar_t tmp[24];
    int i = 0;
    const bool neg = v < 0;
    uint64_t u = neg ? 0 - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
    do {
        tmp[i++] = static_cast<wchar_t>(L'0' + u % 10);
        u /= 10;
    } while (u);
    if (neg) tmp[i++] = L'-';
    while (i && len_ < kCap - 1) buf_[len_++] = tmp[--i];
    return *this;
}

LogLine& LogLine::Ms(const wchar_t* label, int64_t us)
{
    S(L" ").S(label).S(L"=");
    if (us < 0) {
        S(L"-");
        us = -us;
    }
    N(us / 1000).S(L".");
    const int64_t frac = us % 1000;
    if (frac < 100) S(L"0");
    if (frac < 10) S(L"0");
    return N(frac);
}

void LogLine::Commit()
{
    buf_[len_] = 0;

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t head[40];
    const int headLen = wsprintfW(head, L"%04u-%02u-%02u %02u:%02u:%02u.%03u ",
                                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                                  st.wSecond, st.wMilliseconds);

    char out[(40 + kCap) * 3 + 2];
    int n = WideCharToMultiByte(CP_UTF8, 0, head, headLen, out, sizeof(out) - 2, nullptr, nullptr);
    n += WideCharToMultiByte(CP_UTF8, 0, buf_, len_, out + n, static_cast<int>(sizeof(out)) - 2 - n,
                             nullptr, nullptr);
    out[n++] = '\r';
    out[n++] = '\n';

    wchar_t path[MAX_PATH + 32];
    const DWORD tl = GetTempPathW(MAX_PATH, path);
    if (!tl || tl > MAX_PATH) return;
    lstrcpyW(path + tl, L"FolderMenu.trace.log");

    // FILE_APPEND_DATA makes each write an atomic append, so the stub and the
    // resident can log to the same file.
    const HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(h, out, static_cast<DWORD>(n), &written, nullptr);
    CloseHandle(h);
}

}  // namespace fm
