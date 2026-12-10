#include "menu.h"

#include "icons.h"
#include "listing.h"
#include "settings.h"
#include "trace.h"
#include "util.h"

#include <imm.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <deque>
#include <utility>
#include <vector>

namespace fm {

namespace {

constexpr UINT WM_APP_ICONS = WM_APP + 10;  // icon results are waiting

constexpr UINT     kIdFirstItem = 100;
constexpr int      kMaxLabel = 80;  // longer names are cut with an ellipsis
constexpr UINT     kNoEdge = 0xFFFFFFFF;
constexpr size_t   kMaxNodes = 4000;         // menus per open; a process has 10000 USER handles
constexpr uint32_t kEntrySelf = 0xFFFFFFFF;  // Item::entry: the node's own folder
constexpr uint32_t kEntryNone = 0xFFFFFFFE;  // Item::entry: nothing to launch (submenu parent)

// One popup menu. Submenus are created empty and filled when they open.
struct Node {
    HMENU        menu = nullptr;
    std::wstring path;  // folder shown by this menu; empty for the multi-folder root
    Listing      listing;
    bool         populated = false;
};

// One menu item with a command ID (kIdFirstItem + index into ShowCtx::items).
struct Item {
    uint32_t node;   // menu the item is in
    uint32_t entry;  // index into that node's listing, or kEntrySelf / kEntryNone
    HBITMAP  bmp;    // bitmap currently set on the item
};

// State of the menu currently on screen.
struct ShowCtx {
    const Request*    req = nullptr;
    std::deque<Node>  nodes;  // [0] is the root; a deque keeps references stable
    std::vector<Item> items;
    uint32_t gen = 0;  // icon generation of this menu
    int      iconSize = 16;
    int64_t  tStart = 0, tEnum = 0, tSort = 0, tBuild = 0, tTrack = 0;
    uint32_t shown = 0, total = 0;
    uint32_t iconsPending = 0;  // icons that were not cached when the root menu was built
    uint32_t iconsLeft = 0;     // icon work not delivered yet
    bool     foreground = false;
    bool     reported = false;       // the menu has been painted and gone idle once
    bool     iconsDeferred = false;  // icon results arrived before that
};

struct Host {
    HINSTANCE inst;
    HWND      owner;
    bool      resident;
    bool      comReady;
    bool      menuActive;
    void    (*onFirstShown)();
    OwnerHook hook;
    ShowCtx*  cur;
    int64_t   initUs;  // time spent creating the host (trace)
} g;

void ApplyIconResults();

void EnsureCom()
{
    if (g.comReady) return;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    g.comReady = true;
}

// First idle of the menu's modal loop: the menu is created, painted and waiting
// for input. This is the "menu shown" moment all timings are measured to.
void OnMenuShown(ShowCtx& c)
{
    const int64_t tShown = QpcNow();
    c.reported = true;
    const Request& r = *c.req;

    if (r.flags & RF_TRACE) {
        LogLine l;
        l.S(g.resident ? L"[resident]" : L"[fallback]")
            .S(L" items=").N(c.shown).S(L"/").N(c.total)
            .Ms(L"startup", r.startupUs)
            .Ms(L"handoff", QpcToUs(c.tStart - r.qpcMain))
            .Ms(L"enum", QpcToUs(c.tEnum - c.tStart))
            .Ms(L"sort", QpcToUs(c.tSort - c.tEnum))
            .Ms(L"build", QpcToUs(c.tBuild - c.tSort))
            .Ms(L"place", QpcToUs(c.tTrack - c.tBuild))
            .Ms(L"show", QpcToUs(tShown - c.tTrack))
            .Ms(L"total", r.startupUs + QpcToUs(tShown - r.qpcMain))
            .Ms(L"init", g.initUs)
            .S(L" iconsPending=").N(c.iconsPending)
            .S(L" fg=").N(c.foreground)
            .S(L" path=").S(r.path.c_str());
        l.Commit();
    }

    if (g.onFirstShown) {
        const auto fn = g.onFirstShown;
        g.onFirstShown = nullptr;
        fn();
    }
    // Benchmarks: close as soon as the menu is complete (icons included).
    if ((r.flags & RF_AUTOCLOSE) && c.iconsLeft == 0) EndMenu();

    if (c.iconsDeferred) ApplyIconResults();
}

// The popup window that currently displays `menu`, if any.
HWND FindMenuWindow(HMENU menu)
{
    struct Ctx {
        HMENU menu;
        HWND  found;
    } ctx{menu, nullptr};
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            wchar_t cls[16];
            if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) && lstrcmpW(cls, L"#32768") == 0 &&
                reinterpret_cast<HMENU>(SendMessageW(hwnd, MN_GETHMENU, 0, 0)) == c->menu) {
                c->found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

// Icons resolved by the worker: swap them in and repaint the menus they are in.
void ApplyIconResults()
{
    static std::vector<IconResult> results;
    results.clear();
    IconsTakeResults(results);

    ShowCtx* c = g.cur;
    if (!c) return;

    std::vector<uint32_t> dirty;  // nodes whose menu needs a repaint
    bool done = false;
    for (const IconResult& r : results) {
        if (r.gen != c->gen) continue;
        if (r.itemId == kIconsDone) {
            done = true;
            continue;
        }
        const size_t i = r.itemId - kIdFirstItem;
        if (i >= c->items.size() || c->items[i].bmp == r.bmp) continue;
        Item& item = c->items[i];
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_BITMAP;
        mii.hbmpItem = r.bmp;
        if (SetMenuItemInfoW(c->nodes[item.node].menu, r.itemId, FALSE, &mii)) {
            item.bmp = r.bmp;
            bool known = false;
            for (const uint32_t n : dirty) known = known || n == item.node;
            if (!known) dirty.push_back(item.node);
        }
    }
    // Same bitmap size as the placeholder, so no re-layout: a repaint does it.
    for (const uint32_t n : dirty) {
        if (const HWND wnd = FindMenuWindow(c->nodes[n].menu)) InvalidateRect(wnd, nullptr, FALSE);
    }
    if (done) {
        const Request& r = *c->req;
        if ((r.flags & RF_TRACE) && c->iconsLeft) {
            LogLine l;
            l.S(L"[icons]").S(L" resolved=").N(c->iconsLeft)
                .Ms(L"afterTrack", QpcToUs(QpcNow() - c->tTrack))
                .Ms(L"total", r.startupUs + QpcToUs(QpcNow() - r.qpcMain));
            l.Commit();
        }
        c->iconsLeft = 0;
        if ((r.flags & RF_AUTOCLOSE) && c->reported) EndMenu();
    }
}

// Menu text for an entry: .lnk/.url (and, if configured, every file) lose their
// extension, long names are cut, '&' is escaped. `out` holds 2*kMaxLabel+2.
void MakeLabel(const wchar_t* name, int len, bool isDir, const Settings& s, wchar_t* out)
{
    int n = len;
    if (!isDir) {
        int dot = -1;
        for (int i = n - 1; i > 0; --i) {
            if (name[i] == L'.') {
                dot = i;
                break;
            }
        }
        if (dot > 0) {
            const wchar_t* ext = name + dot;
            const bool shortcut = CompareStringOrdinal(ext, -1, L".lnk", -1, TRUE) == CSTR_EQUAL ||
                                  CompareStringOrdinal(ext, -1, L".url", -1, TRUE) == CSTR_EQUAL;
            if (shortcut || !s.showExtensions) n = dot;
        }
    }

    const bool cut = n > kMaxLabel;
    if (cut) {
        n = kMaxLabel - 1;
        if (IS_HIGH_SURROGATE(name[n - 1])) --n;  // don't split a surrogate pair
    }

    int o = 0;
    for (int i = 0; i < n; ++i) {
        if (name[i] == L'&') out[o++] = L'&';
        out[o++] = name[i];
    }
    if (cut) out[o++] = L'…';
    out[o] = 0;
}

UINT AddItem(ShowCtx& c, uint32_t node, uint32_t entry, HBITMAP bmp)
{
    c.items.push_back({node, entry, bmp});
    return kIdFirstItem + static_cast<UINT>(c.items.size() - 1);
}

// Appends a text item without an icon: a command, or a disabled note.
void AppendPlain(ShowCtx& c, uint32_t node, const wchar_t* text, uint32_t entry, bool enabled)
{
    const UINT id = enabled ? AddItem(c, node, entry, nullptr) : 0;
    AppendMenuW(c.nodes[node].menu, MF_STRING | (enabled ? 0 : MF_GRAYED), id, text);
}

uint32_t AddNode(ShowCtx& c, std::wstring path)
{
    Node n;
    n.menu = CreatePopupMenu();
    n.path = std::move(path);
    c.nodes.push_back(std::move(n));
    return static_cast<uint32_t>(c.nodes.size() - 1);
}

bool IsMissingError(DWORD e)
{
    return e == ERROR_PATH_NOT_FOUND || e == ERROR_FILE_NOT_FOUND || e == ERROR_INVALID_NAME ||
           e == ERROR_DIRECTORY || e == ERROR_BAD_PATHNAME || e == ERROR_INVALID_DRIVE;
}

// Fills a node's menu with its folder's contents. Subfolders become (still
// empty) submenus. Returns false, without touching the menu, when `isRoot` and
// the folder does not exist.
bool PopulateNode(ShowCtx& c, uint32_t ni, bool isRoot)
{
    Node& node = c.nodes[ni];
    const Settings& s = GetSettings();

    const bool ok = EnumerateFolder(node.path, s, node.listing);
    if (isRoot) c.tEnum = QpcNow();
    if (isRoot && !ok && IsMissingError(node.listing.error)) return false;
    node.populated = true;

    SortListing(node.listing, s, s.maxItems);
    if (isRoot) {
        c.total = node.listing.total;
        c.shown = static_cast<uint32_t>(node.listing.entries.size());
        c.tSort = QpcNow();
    }

    const HMENU menu = node.menu;
    AppendPlain(c, ni, L"Open this folder", kEntrySelf, true);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    std::vector<IconJob> jobs;      // by extension: fast, done first
    std::vector<IconJob> slowJobs;  // per file: .exe, shortcuts, custom folders
    if (!ok) {
        AppendPlain(c, ni, node.listing.error == ERROR_ACCESS_DENIED ? L"(access denied)" : L"(unavailable)",
                    kEntryNone, false);
    } else if (node.listing.entries.empty()) {
        AppendPlain(c, ni, L"(empty)", kEntryNone, false);
    } else {
        wchar_t label[kMaxLabel * 2 + 2];
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.dwTypeData = label;
        UINT pos = 2;
        const uint32_t count = static_cast<uint32_t>(node.listing.entries.size());
        c.items.reserve(c.items.size() + count + 1);
        for (uint32_t i = 0; i < count; ++i) {
            const Entry& e = node.listing.entries[i];
            const wchar_t* name = node.listing.Name(e);
            MakeLabel(name, e.nameLen, e.IsDir(), s, label);

            IconJob job;
            HBITMAP bmp = IconLookup(node.path, name, e.nameLen, e.attrs, e.write, c.iconSize, job);
            const bool missing = bmp == nullptr;
            if (missing) bmp = IconPlaceholder(c.iconSize, e.IsDir());

            // A subfolder is a submenu, filled in WM_INITMENUPOPUP when (and
            // if) the user opens it.
            const bool submenu = e.IsDir() && c.nodes.size() < kMaxNodes;
            mii.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP;
            mii.wID = AddItem(c, ni, submenu ? kEntryNone : i, bmp);
            mii.hbmpItem = bmp;
            if (submenu) {
                mii.fMask |= MIIM_SUBMENU;
                mii.hSubMenu = c.nodes[AddNode(c, JoinPath(node.path, name))].menu;
            }
            InsertMenuItemW(menu, pos++, TRUE, &mii);

            if (missing) {
                job.itemId = mii.wID;
                (job.key.empty() ? slowJobs : jobs).push_back(std::move(job));
            }
        }
        if (node.listing.total > count) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendPlain(c, ni, L"More… (open folder)", kEntrySelf, true);
        }
    }

    jobs.insert(jobs.end(), std::make_move_iterator(slowJobs.begin()), std::make_move_iterator(slowJobs.end()));
    if (isRoot) c.iconsPending = static_cast<uint32_t>(jobs.size());
    c.iconsLeft += static_cast<uint32_t>(jobs.size());
    IconsSubmit(c.gen, c.iconSize, std::move(jobs));  // worker runs while the menu comes up
    return true;
}

// Root of the main menu when several folders are configured: one submenu each.
void PopulateFolderRoot(ShowCtx& c, const std::vector<std::wstring>& folders)
{
    c.nodes[0].populated = true;
    const HMENU rootMenu = c.nodes[0].menu;
    const Settings& s = GetSettings();

    std::vector<IconJob> jobs;
    wchar_t label[kMaxLabel * 2 + 2];
    MENUITEMINFOW mii{};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP | MIIM_SUBMENU;
    mii.dwTypeData = label;
    UINT pos = 0;
    for (const std::wstring& folder : folders) {
        // Label: the last path component; a drive root is shown as it is.
        const size_t slash = folder.find_last_of(L'\\');
        const wchar_t* leaf = (slash == std::wstring::npos || slash + 1 >= folder.size()) ? folder.c_str()
                                                                                          : folder.c_str() + slash + 1;
        MakeLabel(leaf, static_cast<int>(wcslen(leaf)), true, s, label);

        IconJob job;
        HBITMAP bmp = IconLookup(folder, nullptr, 0, FILE_ATTRIBUTE_DIRECTORY, 0, c.iconSize, job);
        const bool missing = bmp == nullptr;
        if (missing) bmp = IconPlaceholder(c.iconSize, true);

        mii.wID = AddItem(c, 0, kEntryNone, bmp);
        mii.hbmpItem = bmp;
        mii.hSubMenu = c.nodes[AddNode(c, folder)].menu;
        InsertMenuItemW(rootMenu, pos++, TRUE, &mii);

        if (missing) {
            job.itemId = mii.wID;
            jobs.push_back(std::move(job));
        }
    }
    c.shown = c.total = static_cast<uint32_t>(folders.size());
    c.iconsPending = static_cast<uint32_t>(jobs.size());
    c.iconsLeft += c.iconsPending;
    IconsSubmit(c.gen, c.iconSize, std::move(jobs));
}

LRESULT CALLBACK OwnerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g.hook) {
        LRESULT result = 0;
        if (g.hook(hwnd, msg, wp, lp, result)) return result;
    }
    switch (msg) {
    case WM_INITMENUPOPUP:
        // A submenu is about to open: read its folder now.
        if (ShowCtx* c = g.cur) {
            const auto menu = reinterpret_cast<HMENU>(wp);
            for (uint32_t i = 0; i < c->nodes.size(); ++i) {
                if (c->nodes[i].menu == menu) {
                    if (!c->nodes[i].populated) PopulateNode(*c, i, false);
                    break;
                }
            }
        }
        return 0;
    case WM_ENTERIDLE:
        if (wp == MSGF_MENU && g.cur && !g.cur->reported) OnMenuShown(*g.cur);
        return 0;
    case WM_APP_ICONS:
        // The menu's first paint always goes first: results that arrive before
        // it are left with the icon service (which then does not post again)
        // and are applied in one go as soon as the menu is on screen.
        if (g.cur && !g.cur->reported) g.cur->iconsDeferred = true;
        else ApplyIconResults();
        return 0;
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
    case WM_THEMECHANGED:
        IconsRequestFlush();  // icon cache or associations may have changed
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

struct Placement {
    int  x, y;
    UINT flags;
    RECT exclude;
    bool hasExclude;
};

// Edge and rectangle of a taskbar window, if it sits on `mon`.
bool TrayOnMonitor(HWND tray, HMONITOR mon, const RECT& m, UINT& edge, RECT& bar)
{
    RECT r;
    if (!tray || !GetWindowRect(tray, &r) || MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST) != mon) return false;
    if (r.right - r.left >= r.bottom - r.top) {
        edge = (r.top + r.bottom) / 2 < (m.top + m.bottom) / 2 ? ABE_TOP : ABE_BOTTOM;
    } else {
        edge = (r.left + r.right) / 2 < (m.left + m.right) / 2 ? ABE_LEFT : ABE_RIGHT;
    }
    bar = r;
    return true;
}

// The taskbar on the given monitor: which edge it is on, and where.
bool FindTaskbar(HMONITOR mon, const MONITORINFO& mi, UINT& edge, RECT& bar)
{
    const RECT& m = mi.rcMonitor;
    const RECT& w = mi.rcWork;

    if (g.resident) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd) &&
            MonitorFromRect(&abd.rc, MONITOR_DEFAULTTONULL) == mon) {
            edge = abd.uEdge;
            bar = abd.rc;
            return true;
        }
    } else {
        // The fallback stub asks the taskbar window directly: SHAppBarMessage
        // would pull shell32 onto the UI thread before the menu is up.
        if (TrayOnMonitor(FindWindowW(L"Shell_TrayWnd", nullptr), mon, m, edge, bar)) return true;
    }

    // Taskbars on secondary monitors.
    for (HWND tray = nullptr; (tray = FindWindowExW(nullptr, tray, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr;) {
        if (TrayOnMonitor(tray, mon, m, edge, bar)) return true;
    }

    // Last resort: whatever the work area leaves out.
    if (w.bottom < m.bottom) {
        edge = ABE_BOTTOM;
        bar = {m.left, w.bottom, m.right, m.bottom};
    } else if (w.top > m.top) {
        edge = ABE_TOP;
        bar = {m.left, m.top, m.right, w.top};
    } else if (w.left > m.left) {
        edge = ABE_LEFT;
        bar = {m.left, m.top, w.left, m.bottom};
    } else if (w.right < m.right) {
        edge = ABE_RIGHT;
        bar = {w.right, m.top, m.right, m.bottom};
    } else {
        return false;
    }
    return true;
}

// At the cursor, clamped to the work area. When the click was on the taskbar
// the menu is anchored to the taskbar's inner edge and opens away from it.
Placement ComputePlacement(POINT pt)
{
    Placement p{pt.x, pt.y, TPM_LEFTALIGN | TPM_TOPALIGN, {}, false};

    const HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return p;
    const RECT& w = mi.rcWork;

    UINT edge = kNoEdge;
    RECT bar{};
    if (FindTaskbar(mon, mi, edge, bar) && PtInRect(&bar, pt)) {
        switch (edge) {
        case ABE_BOTTOM:
            p.y = bar.top;
            p.flags = TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL;
            break;
        case ABE_TOP:
            p.y = bar.bottom;
            p.flags = TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL;
            break;
        case ABE_LEFT:
            p.x = bar.right;
            p.flags = TPM_LEFTALIGN | TPM_TOPALIGN | TPM_HORIZONTAL;
            break;
        case ABE_RIGHT:
            p.x = bar.left;
            p.flags = TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_HORIZONTAL;
            break;
        }
        p.exclude = bar;
        p.hasExclude = true;
    }

    if (p.x < w.left) p.x = w.left;
    if (p.x > w.right) p.x = w.right;
    if (p.y < w.top) p.y = w.top;
    if (p.y > w.bottom) p.y = w.bottom;
    return p;
}

// Foreground + TrackPopupMenuEx + the WM_NULL that makes the menu dismissable.
UINT TrackMenu(HMENU menu, POINT pt, ShowCtx* ctx)
{
    const Placement p = ComputePlacement(pt);
    TPMPARAMS tpm{};
    tpm.cbSize = sizeof(tpm);
    tpm.rcExclude = p.exclude;

    // Popup-menu foreground quirk: the owner must be the foreground window or
    // the menu will not dismiss when the user clicks elsewhere.
    const bool foreground = SetForegroundWindow(g.owner) != 0;

    g.cur = ctx;
    g.menuActive = true;
    if (ctx) {
        ctx->foreground = foreground;
        ctx->tTrack = QpcNow();
    }
    const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
        menu, p.flags | TPM_RETURNCMD | TPM_NOANIMATION | TPM_LEFTBUTTON, p.x, p.y, g.owner,
        p.hasExclude ? &tpm : nullptr));
    g.menuActive = false;
    g.cur = nullptr;
    PostMessageW(g.owner, WM_NULL, 0, 0);  // second half of the foreground quirk
    return cmd;
}

void Launch(const std::wstring& path, const wchar_t* dir)
{
    EnsureCom();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    // The fallback stub exits right after launching, so it must wait for the
    // launch to be handed off; the resident keeps pumping messages.
    sei.fMask = g.resident ? 0 : SEE_MASK_NOASYNC;
    sei.hwnd = g.owner;
    sei.lpFile = path.c_str();
    sei.lpDirectory = dir;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);  // on failure the shell shows its own error UI
}

void ShowMissing(const std::wstring& path)
{
    std::wstring text = L"Folder not found:\n\n";
    text += path;
    SetForegroundWindow(g.owner);
    MessageBoxW(g.owner, text.c_str(), L"FolderMenu", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}

}  // namespace

bool InitMenuHost(HINSTANCE inst, bool resident, void (*onFirstShown)(), const wchar_t* appId)
{
    const int64_t t0 = QpcNow();
    g.inst = inst;
    g.resident = resident;
    g.onFirstShown = onFirstShown;

    // First thing: the icon worker starts loading the shell DLLs in parallel
    // with everything the UI thread still has to do.
    IconsStart(resident, appId);

    // This thread only ever shows menus. Without IME, Windows does not load the
    // text-input framework (msctf and friends) on the first activation, which
    // is a one-time ~13 ms in front of the first menu of a process.
    ImmDisableIME(0);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = inst;
    wc.lpszClassName = kOwnerClass;
    if (!RegisterClassExW(&wc)) return false;

    // Never shown. A top-level (not message-only) window, because the menu owner
    // has to be able to become the foreground window.
    g.owner = CreateWindowExW(WS_EX_TOOLWINDOW, kOwnerClass, L"FolderMenu", WS_POPUP, 0, 0, 0, 0,
                              nullptr, nullptr, inst, nullptr);
    if (!g.owner) return false;
    IconsSetNotify(g.owner, WM_APP_ICONS);
    g.initUs = QpcToUs(QpcNow() - t0);
    return true;
}

void SetOwnerHook(OwnerHook hook)
{
    g.hook = hook;
}

HWND MenuOwner()
{
    return g.owner;
}

void WarmUp()
{
    EnsureCom();
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    SHAppBarMessage(ABM_GETTASKBARPOS, &abd);  // loads shell32
    StrCmpLogicalW(L"a", L"b");                // loads shlwapi
    GetSettings();
}

bool MenuActive()
{
    return g.menuActive;
}

UINT ShowCommandMenu(HMENU menu, POINT pt)
{
    return TrackMenu(menu, pt, nullptr);
}

void ShowFolderMenu(const Request& req)
{
    ShowCtx ctx;
    ctx.req = &req;
    ctx.tStart = QpcNow();

    // The main menu: what it shows depends on how many folders are set up.
    const bool mainMenu = req.path == kMainMenu;
    std::vector<std::wstring> folders;
    if (mainMenu) {
        folders = GetSettings().folders;
        if (folders.empty()) {
            StartSelf(L"/setup");  // nothing to show yet: let the user add folders
            return;
        }
    }
    const bool multi = folders.size() > 1;

    ctx.gen = IconsBegin();
    AddNode(ctx, multi ? std::wstring() : (mainMenu ? folders[0] : req.path));
    const HMENU menu = ctx.nodes[0].menu;
    if (!menu) {
        IconsEnd();
        return;
    }

    // Put the (invisible) owner on the clicked monitor, so it and the menu use
    // that monitor's DPI, and size the icons for it.
    SetWindowPos(g.owner, nullptr, req.pt.x, req.pt.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ctx.iconSize = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(g.owner));

    if (multi) {
        ctx.tEnum = ctx.tSort = QpcNow();
        PopulateFolderRoot(ctx, folders);
    } else if (!PopulateNode(ctx, 0, true)) {
        const std::wstring missing = ctx.nodes[0].path;
        IconsEnd();
        DestroyMenu(menu);
        ShowMissing(missing);
        return;
    }
    ctx.tBuild = QpcNow();

    const UINT cmd = TrackMenu(menu, req.pt, &ctx);

    IconsEnd();
    DestroyMenu(menu);  // takes the attached submenus with it
    IconsTrim();

    if (cmd >= kIdFirstItem && cmd - kIdFirstItem < ctx.items.size()) {
        const Item& item = ctx.items[cmd - kIdFirstItem];
        const Node& node = ctx.nodes[item.node];
        if (item.entry == kEntrySelf) {
            Launch(node.path, nullptr);
        } else if (item.entry < node.listing.entries.size()) {
            Launch(JoinPath(node.path, node.listing.Name(node.listing.entries[item.entry])), node.path.c_str());
        }
    }
}

}  // namespace fm
