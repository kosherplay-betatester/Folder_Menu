#include "setup.h"

#include "settings.h"
#include "util.h"
#include "../res/resource.h"

#include <commctrl.h>
#include <objbase.h>
#include <propidl.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstring>
#include <utility>
#include <vector>

namespace fm {

namespace {

// System.AppUserModel.ID
const PROPERTYKEY kAppUserModelId = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"FolderMenu";
constexpr wchar_t kSetupMutex[] = L"Local\\FolderMenu.Setup.v1";
constexpr wchar_t kSetupTitle[] = L"FolderMenu settings";  // must match the dialog caption
constexpr wchar_t kAppTitle[] = L"FolderMenu";
constexpr wchar_t kMenuArg[] = L"/menu";
constexpr wchar_t kWholeMenuText[] = L"(the whole menu)";

template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (p) p->Release(); }
    T*  operator->() const { return p; }
    T** operator&() { return &p; }
    explicit operator bool() const { return p != nullptr; }
};

struct Shortcut {
    std::wstring lnk;     // full path of the .lnk
    std::wstring name;    // file name without extension
    std::wstring target;  // the folder it opens, or kMainMenu
};

struct State {
    HINSTANCE inst = nullptr;
    HWND      dlg = nullptr;
    std::vector<Shortcut> shortcuts;
    bool      loading = false;  // controls are being filled, ignore notifications
} st;

bool IsDirectory(const std::wstring& path)
{
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool SamePath(const std::wstring& a, const std::wstring& b)
{
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}

std::wstring Trimmed(std::wstring s)
{
    while (!s.empty() && (s.back() == L' ' || s.back() == L'"')) s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == L' ' || s[start] == L'"')) ++start;
    s.erase(0, start);
    return s;
}

void Warn(const wchar_t* text)
{
    MessageBoxW(st.dlg, text, kAppTitle, MB_OK | MB_ICONWARNING);
}

void NotifyResident()
{
    if (const HWND ipc = FindResident()) PostMessageW(ipc, kMsgReload, 0, 0);
}

// Writes the settings and tells the resident. Complains once if that fails.
bool Store(const Settings& s)
{
    if (!SaveSettings(s)) {
        Warn(L"The settings could not be saved to FolderMenu.ini next to the program.\n"
             L"Is the program in a folder you cannot write to?");
        return false;
    }
    NotifyResident();
    return true;
}

int SelectedRow(int listId)
{
    return ListView_GetNextItem(GetDlgItem(st.dlg, listId), -1, LVNI_SELECTED);
}

void SelectRow(int listId, int row)
{
    const HWND list = GetDlgItem(st.dlg, listId);
    ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(list, row, FALSE);
}

void AddRow(HWND list, int row, const std::wstring& first, const std::wstring& second, const std::wstring& iconOf)
{
    SHFILEINFOW sfi{};
    SHGetFileInfoW(iconOf.c_str(), FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_IMAGE;
    item.iItem = row;
    item.pszText = const_cast<wchar_t*>(first.c_str());
    item.iImage = sfi.iIcon;
    ListView_InsertItem(list, &item);
    ListView_SetItemText(list, row, 1, const_cast<wchar_t*>(second.c_str()));
}

void InitList(int listId, const wchar_t* first, const wchar_t* second, int firstPercent)
{
    const HWND list = GetDlgItem(st.dlg, listId);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);

    // The system image list, shared (LVS_SHAREIMAGELISTS): real shell icons.
    SHFILEINFOW sfi{};
    const auto sysList = reinterpret_cast<HIMAGELIST>(
        SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                       SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
    ListView_SetImageList(list, sysList, LVSIL_SMALL);

    RECT rc;
    GetClientRect(list, &rc);
    const int width = rc.right - rc.left - GetSystemMetrics(SM_CXVSCROLL);
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = const_cast<wchar_t*>(first);
    col.cx = width * firstPercent / 100;
    ListView_InsertColumn(list, 0, &col);
    col.pszText = const_cast<wchar_t*>(second);
    col.cx = width - col.cx;
    ListView_InsertColumn(list, 1, &col);
}

std::wstring LeafName(const std::wstring& folder)
{
    const size_t slash = folder.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash + 1 >= folder.size()) return folder;
    return folder.substr(slash + 1);
}

// ------------------------------------------------------------ menu folders

void UpdateFolderButtons()
{
    const int sel = SelectedRow(IDC_FOLDERS);
    const int count = static_cast<int>(GetSettings().folders.size());
    EnableWindow(GetDlgItem(st.dlg, IDC_REMOVE), sel >= 0);
    EnableWindow(GetDlgItem(st.dlg, IDC_UP), sel > 0);
    EnableWindow(GetDlgItem(st.dlg, IDC_DOWN), sel >= 0 && sel < count - 1);
    EnableWindow(GetDlgItem(st.dlg, IDC_CREATE), sel >= 0);
    EnableWindow(GetDlgItem(st.dlg, IDC_CREATEALL), count > 0);
}

void FillFolders(int select)
{
    const HWND list = GetDlgItem(st.dlg, IDC_FOLDERS);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    int row = 0;
    for (const std::wstring& f : GetSettings().folders) AddRow(list, row++, LeafName(f), f, f);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    if (select >= 0 && select < row) SelectRow(IDC_FOLDERS, select);
    UpdateFolderButtons();
}

// Folder picker. Empty string when cancelled.
std::wstring PickFolder()
{
    std::wstring result;
    Com<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
    FILEOPENDIALOGOPTIONS opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Choose a folder to show in the menu");
    if (dlg->Show(st.dlg) != S_OK) return result;
    Com<IShellItem> item;
    if (FAILED(dlg->GetResult(&item))) return result;
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
        // Normalized exactly like the stub does it, so the taskbar identity matches.
        std::vector<wchar_t> buf(kMaxPathChars);
        const size_t n = NormalizeFolderPath(path, buf.data(), buf.size());
        result.assign(buf.data(), n);
    }
    CoTaskMemFree(path);
    return result;
}

void OnAddFolder()
{
    const std::wstring folder = PickFolder();
    if (folder.empty()) return;

    Settings s = GetSettings();
    for (size_t i = 0; i < s.folders.size(); ++i) {
        if (SamePath(s.folders[i], folder)) {  // already there: just show it
            SelectRow(IDC_FOLDERS, static_cast<int>(i));
            return;
        }
    }
    s.folders.push_back(folder);
    if (Store(s)) FillFolders(static_cast<int>(s.folders.size() - 1));
}

void OnRemoveFolder()
{
    const int sel = SelectedRow(IDC_FOLDERS);
    Settings s = GetSettings();
    if (sel < 0 || static_cast<size_t>(sel) >= s.folders.size()) return;
    s.folders.erase(s.folders.begin() + sel);
    if (Store(s)) FillFolders(sel < static_cast<int>(s.folders.size()) ? sel : sel - 1);
}

void OnMoveFolder(int delta)
{
    const int sel = SelectedRow(IDC_FOLDERS);
    Settings s = GetSettings();
    const int to = sel + delta;
    if (sel < 0 || to < 0 || static_cast<size_t>(sel) >= s.folders.size() || static_cast<size_t>(to) >= s.folders.size()) return;
    std::swap(s.folders[static_cast<size_t>(sel)], s.folders[static_cast<size_t>(to)]);
    if (Store(s)) FillFolders(to);
}

// ---------------------------------------------------------------- shortcuts

// %APPDATA%\Microsoft\Windows\Start Menu\Programs\FolderMenu
std::wstring ShortcutsDir()
{
    wchar_t programs[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, programs))) {
        return {};
    }
    std::wstring dir = programs;
    dir += L"\\FolderMenu";
    return dir;
}

bool OpenLink(const std::wstring& lnk, DWORD mode, Com<IShellLinkW>& link, Com<IPersistFile>& file)
{
    return SUCCEEDED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
           SUCCEEDED(link.p->QueryInterface(IID_PPV_ARGS(&file))) && SUCCEEDED(file->Load(lnk.c_str(), mode));
}

bool ReadShortcut(const std::wstring& lnk, Shortcut& out)
{
    Com<IShellLinkW> link;
    Com<IPersistFile> file;
    if (!OpenLink(lnk, STGM_READ, link, file)) return false;

    std::vector<wchar_t> args(4096);
    if (FAILED(link->GetArguments(args.data(), static_cast<int>(args.size())))) return false;
    std::wstring target = Trimmed(args.data());
    if (target.empty()) return false;
    if (SamePath(target, kMenuArg)) target = kMainMenu;

    out.lnk = lnk;
    out.target = std::move(target);
    out.name = LeafName(lnk);
    if (out.name.size() > 4) out.name.resize(out.name.size() - 4);  // ".lnk"
    return true;
}

void LoadShortcuts()
{
    st.shortcuts.clear();
    const std::wstring dir = ShortcutsDir();
    if (dir.empty()) return;

    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        Shortcut s;
        if (ReadShortcut(dir + L"\\" + fd.cFileName, s)) st.shortcuts.push_back(std::move(s));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

int SelectedShortcut()
{
    const int i = SelectedRow(IDC_LIST);
    return (i >= 0 && static_cast<size_t>(i) < st.shortcuts.size()) ? i : -1;
}

void UpdateShortcutButtons()
{
    const BOOL has = SelectedShortcut() >= 0;
    EnableWindow(GetDlgItem(st.dlg, IDC_CHANGEICON), has);
    EnableWindow(GetDlgItem(st.dlg, IDC_DELETE), has);
    EnableWindow(GetDlgItem(st.dlg, IDC_REVEAL), has);
}

void FillShortcuts(const std::wstring& selectLnk)
{
    const HWND list = GetDlgItem(st.dlg, IDC_LIST);
    LoadShortcuts();
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    int row = 0, select = -1;
    for (const Shortcut& s : st.shortcuts) {
        if (SamePath(s.lnk, selectLnk)) select = row;
        AddRow(list, row++, s.name, s.target == kMainMenu ? kWholeMenuText : s.target, s.lnk);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    if (select >= 0) SelectRow(IDC_LIST, select);
    UpdateShortcutButtons();
}

// Opens the shortcuts folder in Explorer with the shortcut selected.
void Reveal(const std::wstring& lnk)
{
    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(lnk.c_str())) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
    }
}

// File name for a folder's shortcut: its display name, minus what a file name
// cannot contain.
std::wstring ShortcutNameFor(const std::wstring& folder)
{
    std::wstring name;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(folder.c_str(), 0, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME) && sfi.szDisplayName[0]) {
        name = sfi.szDisplayName;
    } else {
        name = LeafName(folder);
    }
    std::wstring clean;
    for (const wchar_t c : name) {
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) continue;
        clean += c;
    }
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) clean.pop_back();
    if (clean.empty()) clean = L"Folder";
    return clean;
}

// Where the folder's own icon comes from: its desktop.ini icon if it has one,
// otherwise the standard folder icon.
void FolderIconLocation(const std::wstring& folder, std::wstring& path, int& index)
{
    path.clear();
    index = 0;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(folder.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICONLOCATION) && sfi.szDisplayName[0]) {
        path = sfi.szDisplayName;
        index = sfi.iIcon;
        return;
    }
    SHSTOCKICONINFO sii{};
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_ICONLOCATION, &sii))) {
        path = sii.szPath;
        index = sii.iIcon;
    }
}

// Creates the shortcut for a folder (or, with kMainMenu, for the whole menu).
// Returns its path; `existed` tells whether it was already there.
std::wstring CreateShortcut(const std::wstring& target, bool& existed)
{
    existed = false;
    for (const Shortcut& s : st.shortcuts) {
        if (SamePath(s.target, target)) {
            existed = true;
            return s.lnk;
        }
    }

    const std::wstring dir = ShortcutsDir();
    wchar_t exe[MAX_PATH];
    if (dir.empty() || !ExePath(exe, MAX_PATH)) return {};
    CreateDirectoryW(dir.c_str(), nullptr);

    const bool whole = target == kMainMenu;
    const std::wstring base = dir + L"\\" + (whole ? std::wstring(kAppTitle) : ShortcutNameFor(target));
    std::wstring lnk = base + L".lnk";
    for (int n = 2; GetFileAttributesW(lnk.c_str()) != INVALID_FILE_ATTRIBUTES && n < 100; ++n) {
        wchar_t suffix[16];
        wsprintfW(suffix, L" (%d).lnk", n);
        lnk = base + suffix;
    }

    Com<IShellLinkW> link;
    if (FAILED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return {};

    const std::wstring args = whole ? std::wstring(kMenuArg) : L"\"" + target + L"\"";
    link->SetPath(exe);
    link->SetArguments(args.c_str());
    link->SetDescription(whole ? L"FolderMenu" : (target.size() < INFOTIPSIZE ? target.c_str() : kAppTitle));

    // Default icon: the folder's own icon; the program's icon for the whole menu.
    std::wstring iconPath;
    int iconIndex = 0;
    if (!whole) FolderIconLocation(target, iconPath, iconIndex);
    if (iconPath.empty()) link->SetIconLocation(exe, 0);
    else link->SetIconLocation(iconPath.c_str(), iconIndex);

    // The unique AppUserModelID is what gives this shortcut its own taskbar
    // button instead of being grouped with the other FolderMenu shortcuts.
    wchar_t appId[kAppIdChars];
    AppIdForFolder(target.c_str(), appId);
    Com<IPropertyStore> props;
    if (SUCCEEDED(link.p->QueryInterface(IID_PPV_ARGS(&props)))) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        const size_t bytes = (wcslen(appId) + 1) * sizeof(wchar_t);
        pv.pwszVal = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
        if (pv.pwszVal) {
            memcpy(pv.pwszVal, appId, bytes);
            pv.vt = VT_LPWSTR;
            props->SetValue(kAppUserModelId, pv);
            props->Commit();
            PropVariantClear(&pv);
        }
    }

    Com<IPersistFile> file;
    if (FAILED(link.p->QueryInterface(IID_PPV_ARGS(&file))) || FAILED(file->Save(lnk.c_str(), TRUE))) return {};
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, lnk.c_str(), nullptr);
    return lnk;
}

void OnCreateShortcut(bool whole)
{
    std::wstring target = kMainMenu;
    if (!whole) {
        const int sel = SelectedRow(IDC_FOLDERS);
        const auto& folders = GetSettings().folders;
        if (sel < 0 || static_cast<size_t>(sel) >= folders.size()) return;
        target = folders[static_cast<size_t>(sel)];
        if (!IsDirectory(target)) {
            Warn(L"That folder does not exist (any more).");
            return;
        }
    }

    bool existed = false;
    const std::wstring lnk = CreateShortcut(target, existed);
    if (lnk.empty()) {
        MessageBoxW(st.dlg, L"The shortcut could not be created.", kAppTitle, MB_OK | MB_ICONERROR);
        return;
    }
    FillShortcuts(lnk);
    Reveal(lnk);
    MessageBoxW(st.dlg,
                existed ? L"This shortcut already exists; it is selected in the Explorer window that just opened.\n\n"
                          L"To put it on the taskbar:\n\n"
                          L"    right-click the shortcut  \u2192  Show more options  \u2192  Pin to taskbar"
                        : L"Shortcut created.\n\n"
                          L"Windows 11 does not let programs pin to the taskbar, so one manual step is left.\n"
                          L"In the Explorer window that just opened:\n\n"
                          L"    right-click the shortcut  \u2192  Show more options  \u2192  Pin to taskbar\n\n"
                          L"Want another icon? Use \"Change icon\u2026\" here first, then pin.",
                kAppTitle, MB_OK | MB_ICONINFORMATION);
}

void OnChangeIcon()
{
    const int i = SelectedShortcut();
    if (i < 0) return;
    const std::wstring lnk = st.shortcuts[static_cast<size_t>(i)].lnk;

    Com<IShellLinkW> link;
    Com<IPersistFile> file;
    if (!OpenLink(lnk, STGM_READWRITE, link, file)) return;

    wchar_t raw[MAX_PATH] = L"";
    wchar_t path[MAX_PATH] = L"";
    int index = 0;
    link->GetIconLocation(raw, MAX_PATH, &index);
    ExpandEnvironmentStringsW(raw, path, MAX_PATH);
    if (!PickIconDlg(st.dlg, path, MAX_PATH, &index)) return;

    link->SetIconLocation(path, index);
    if (FAILED(file->Save(lnk.c_str(), TRUE))) {
        Warn(L"The icon could not be saved.");
        return;
    }
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, lnk.c_str(), nullptr);
    FillShortcuts(lnk);
}

// To the Recycle Bin, so a wrong click can be undone.
void OnDeleteShortcut()
{
    const int i = SelectedShortcut();
    if (i < 0) return;
    std::wstring from = st.shortcuts[static_cast<size_t>(i)].lnk;
    from.push_back(L'\0');  // double-NUL terminated list
    SHFILEOPSTRUCTW op{};
    op.hwnd = st.dlg;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
    SHFileOperationW(&op);
    FillShortcuts({});
}

// ------------------------------------------------------------------ options

// The Run entry that starts the resident at logon; empty if there is none.
std::wstring LogonCommand()
{
    wchar_t value[MAX_PATH + 32] = L"";
    DWORD size = sizeof(value) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) {
        return {};
    }
    return value;
}

std::wstring WantedLogonCommand()
{
    wchar_t exe[MAX_PATH];
    if (!ExePath(exe, MAX_PATH)) return {};
    return L"\"" + std::wstring(exe) + L"\" /resident";
}

bool SetLogon(bool enable)
{
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS rc;
    if (enable) {
        const std::wstring cmd = WantedLogonCommand();
        rc = RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(key, kRunValue);
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

void LoadOptions()
{
    st.loading = true;
    const Settings& s = GetSettings();
    CheckDlgButton(st.dlg, IDC_TRAY, s.trayIcon ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(st.dlg, IDC_HIDDEN, s.showHidden ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(st.dlg, IDC_FOLDERSFIRST, s.foldersFirst ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(st.dlg, IDC_EXTENSIONS, s.showExtensions ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemInt(st.dlg, IDC_MAXITEMS, s.maxItems, FALSE);
    SendDlgItemMessageW(st.dlg, IDC_MAXITEMS, EM_SETLIMITTEXT, 5, 0);

    // If the exe was moved since the entry was written, point it at this copy.
    const std::wstring current = LogonCommand();
    if (!current.empty() && !SamePath(current, WantedLogonCommand())) SetLogon(true);
    CheckDlgButton(st.dlg, IDC_LOGON, current.empty() ? BST_UNCHECKED : BST_CHECKED);
    st.loading = false;
}

// Options apply as soon as they are changed.
void SaveOptions()
{
    if (st.loading) return;
    Settings s = GetSettings();
    s.trayIcon = IsDlgButtonChecked(st.dlg, IDC_TRAY) == BST_CHECKED;
    s.showHidden = IsDlgButtonChecked(st.dlg, IDC_HIDDEN) == BST_CHECKED;
    s.foldersFirst = IsDlgButtonChecked(st.dlg, IDC_FOLDERSFIRST) == BST_CHECKED;
    s.showExtensions = IsDlgButtonChecked(st.dlg, IDC_EXTENSIONS) == BST_CHECKED;
    BOOL ok = FALSE;
    const UINT maxItems = GetDlgItemInt(st.dlg, IDC_MAXITEMS, &ok, FALSE);
    if (ok && maxItems >= 1 && maxItems <= 10000) s.maxItems = maxItems;
    Store(s);
}

// ------------------------------------------------------------------- dialog

void InitDialog(HWND dlg)
{
    st.dlg = dlg;

    const HICON big = static_cast<HICON>(LoadImageW(st.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                                    GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    const HICON smallIcon = static_cast<HICON>(LoadImageW(st.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                                      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    SendMessageW(dlg, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    SendMessageW(dlg, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));

    InitList(IDC_FOLDERS, L"Name", L"Folder", 32);
    InitList(IDC_LIST, L"Shortcut", L"Opens", 32);
    FillFolders(GetSettings().folders.empty() ? -1 : 0);
    FillShortcuts({});
    LoadOptions();
}

INT_PTR CALLBACK DlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG:
        InitDialog(dlg);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_ADD:
            OnAddFolder();
            return TRUE;
        case IDC_REMOVE:
            OnRemoveFolder();
            return TRUE;
        case IDC_UP:
            OnMoveFolder(-1);
            return TRUE;
        case IDC_DOWN:
            OnMoveFolder(+1);
            return TRUE;
        case IDC_CREATEALL:
            OnCreateShortcut(true);
            return TRUE;
        case IDC_CREATE:
            OnCreateShortcut(false);
            return TRUE;
        case IDC_CHANGEICON:
            OnChangeIcon();
            return TRUE;
        case IDC_DELETE:
            OnDeleteShortcut();
            return TRUE;
        case IDC_REVEAL:
            if (const int i = SelectedShortcut(); i >= 0) Reveal(st.shortcuts[static_cast<size_t>(i)].lnk);
            return TRUE;
        case IDC_LOGON:
            if (!st.loading && !SetLogon(IsDlgButtonChecked(dlg, IDC_LOGON) == BST_CHECKED)) {
                Warn(L"The start-at-sign-in setting could not be changed.");
            }
            return TRUE;
        case IDC_TRAY:
        case IDC_HIDDEN:
        case IDC_FOLDERSFIRST:
        case IDC_EXTENSIONS:
            SaveOptions();
            return TRUE;
        case IDC_MAXITEMS:
            if (HIWORD(wp) == EN_CHANGE) SaveOptions();
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, 0);
            return TRUE;
        }
        break;

    case WM_NOTIFY: {
        const auto* hdr = reinterpret_cast<const NMHDR*>(lp);
        if (hdr->code == LVN_ITEMCHANGED) {
            if (hdr->idFrom == IDC_FOLDERS) UpdateFolderButtons();
            else if (hdr->idFrom == IDC_LIST) UpdateShortcutButtons();
        }
        break;
    }
    }
    return FALSE;
}

}  // namespace

int RunSetup(HINSTANCE inst)
{
    // One settings window at a time: a second start just brings it to the front.
    const HANDLE mutex = CreateMutexW(nullptr, TRUE, kSetupMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (const HWND existing = FindWindowW(L"#32770", kSetupTitle)) {
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(mutex);
        return 0;
    }

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    st.inst = inst;
    DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_SETUP), nullptr, DlgProc, 0);

    if (SUCCEEDED(com)) CoUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}

}  // namespace fm
