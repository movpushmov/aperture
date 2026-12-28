// A managed install may be launched as a standalone MSI. Retain a private
// copy until commit, including when the installer cannot restore an
// unversioned file it replaced. Only the package manifest supplies names.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <msi.h>
#include <msiquery.h>
#include <shlobj.h>
#include <strsafe.h>
#include <wchar.h>
#include "payload.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define ACTION(name) __declspec(dllexport) UINT WINAPI name(MSIHANDLE msi)
typedef wchar_t Path[512];
typedef struct { Path app, backup, shortcut, saved; } Paths;

static void message(MSIHANDLE msi, const wchar_t *text) {
    MSIHANDLE record = MsiCreateRecord(0);
    if (record) {
        MsiRecordSetStringW(record, 0, text);
        MsiProcessMessage(msi, INSTALLMESSAGE_INFO, record);
        MsiCloseHandle(record);
    }
}

// Windows Installer can retain a product after rollback but lose its
// UpgradeCode association. Supplement FindRelatedProducts with the package's
// known older machine-wide product IDs. Never uninstall anything here.
ACTION(AperturePrevious) {
    wchar_t products[4096] = {0};
    DWORD length = COUNT(products);
    UINT result = MsiGetPropertyW(msi, L"WIX_UPGRADE_DETECTED", products, &length);
    if (result != ERROR_SUCCESS) return result;
    BOOL changed = FALSE;
    for (size_t i = 0; previous[i]; ++i) {
        const wchar_t *code = previous[i];
        const wchar_t *p = products;
        while (*p) {
            const wchar_t *end = wcschr(p, L';');
            size_t n = end ? (size_t)(end - p) : wcslen(p);
            if (n == 38 && !_wcsnicmp(p, code, n)) break;
            p += n + (end != NULL);
        }
        if (*p) continue;
        wchar_t name[64];
        DWORD count = COUNT(name);
        if (MsiGetProductInfoExW(code, NULL, MSIINSTALLCONTEXT_MACHINE, L"InstalledProductName",
                                name, &count) != ERROR_SUCCESS || wcscmp(name, L"Aperture")) continue;
        if ((products[0] && FAILED(StringCchCatW(products, COUNT(products), L";"))) ||
            FAILED(StringCchCatW(products, COUNT(products), code))) return ERROR_INSTALL_FAILURE;
        changed = TRUE;
    }
    if (!changed) return ERROR_SUCCESS;
    message(msi, L"Aperture: recovered previous machine installation after rollback.");
    return MsiSetPropertyW(msi, L"WIX_UPGRADE_DETECTED", products);
}

// Match the machine-wide installation even when the installer resolves
// ProgramMenuFolder to the launching user's profile. Never elevate writes
// into an individual user's Start menu. CostFinalize has already run.
ACTION(ApertureMenu) {
    wchar_t menu[MAX_PATH], actual[512];
    DWORD length = COUNT(actual);
    if (SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, SHGFP_TYPE_CURRENT, menu) != S_OK)
        return ERROR_SUCCESS;
    if (MsiGetTargetPathW(msi, L"ProgramMenuFolder", actual, &length) == ERROR_SUCCESS) {
        if (length && actual[length - 1] == L'\\') actual[length - 1] = 0;
        if (lstrcmpiW(actual, menu) == 0) return ERROR_SUCCESS;
    }
    return MsiSetTargetPathW(msi, L"ProgramMenuFolder", menu);
}

ACTION(AperturePlan) {
    GUID guid;
    wchar_t id[40];
    if (FAILED(CoCreateGuid(&guid)) || StringFromGUID2(&guid, id, COUNT(id)) != 39 ||
        MsiSetPropertyW(msi, L"ApertureRestore", id) != ERROR_SUCCESS ||
        MsiSetPropertyW(msi, L"ApertureBackup", id) != ERROR_SUCCESS ||
        MsiSetPropertyW(msi, L"ApertureCommit", id) != ERROR_SUCCESS) return ERROR_INSTALL_FAILURE;
    return ERROR_SUCCESS;
}

static BOOL join(Path dest, const wchar_t *parent, const wchar_t *item) {
    return SUCCEEDED(StringCchPrintfW(dest, 512, L"%ls\\%ls", parent, item));
}

// Reject all externally supplied paths. Deferred actions receive just the
// transaction GUID and reconstruct the two machine-wide locations.
static BOOL get_paths(MSIHANDLE msi, Paths *p) {
    wchar_t root[MAX_PATH], menu[MAX_PATH], id[40];
    DWORD n = COUNT(id);
    if (MsiGetPropertyW(msi, L"CustomActionData", id, &n) != ERROR_SUCCESS ||
        n != 38 || id[0] != L'{' || id[37] != L'}') return FALSE;
    for (DWORD i = 1; i < 37; ++i) {
        if (i == 9 || i == 14 || i == 19 || i == 24) {
            if (id[i] != L'-') return FALSE;
        } else if (!id[i] || !wcschr(L"0123456789abcdefABCDEF", id[i])) return FALSE;
    }
    return SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, root) == S_OK &&
        SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, SHGFP_TYPE_CURRENT, menu) == S_OK &&
        join(p->app, root, L"Aperture") &&
        SUCCEEDED(StringCchPrintfW(p->backup, COUNT(p->backup), L"%ls.restore-%ls", p->app, id)) &&
        join(p->shortcut, menu, L"Aperture.lnk") && join(p->saved, p->backup, L"StartMenu.lnk");
}

// 1 exists, 0 missing, -1 unexpected type, access denied or reparse point.
static int check(const wchar_t *name, BOOL directory) {
    DWORD attr = GetFileAttributesW(name);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    return (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ==
        (directory ? FILE_ATTRIBUTE_DIRECTORY : 0) ? 1 : -1;
}

static BOOL copy(const wchar_t *source, const wchar_t *target, BOOL restore) {
    int valid = check(source, FALSE);
    if (valid <= 0) return valid == 0;
    if (CopyFileW(source, target, TRUE)) return TRUE;
    return restore && GetLastError() == ERROR_FILE_EXISTS && check(target, FALSE) == 1;
}

static BOOL transfer(const Paths *p, BOOL restore) {
    Path a, b;
    const wchar_t *from = restore ? p->backup : p->app;
    const wchar_t *to = restore ? p->app : p->backup;
    // Every parent is checked before any child. User projects, plugins
    // and any unrecognised data in the application folder are untouched.
    for (size_t i = 0; i < COUNT(directories); ++i) {
        if (!join(a, from, directories[i]) || !join(b, to, directories[i]) || check(a, TRUE) < 0)
            return FALSE;
        if (check(b, TRUE) == 0 && !CreateDirectoryW(b, NULL)) return FALSE;
        if (check(b, TRUE) != 1) return FALSE;
    }
    for (size_t i = 0; i < COUNT(files); ++i) {
        if (!join(a, from, files[i]) || !join(b, to, files[i]) || !copy(a, b, restore)) return FALSE;
    }
    return restore ? copy(p->saved, p->shortcut, TRUE) : copy(p->shortcut, p->saved, FALSE);
}

// Never recurse through a filesystem tree or delete unknown files.
static BOOL discard(const Paths *p) {
    Path item;
    if (check(p->backup, TRUE) != 1) return FALSE;
    for (size_t i = 1; i < COUNT(directories); ++i) {
        if (!join(item, p->backup, directories[i]) || check(item, TRUE) < 0) return FALSE;
    }
    for (size_t i = 0; i < COUNT(files); ++i) {
        if (join(item, p->backup, files[i]) && check(item, FALSE) == 1) DeleteFileW(item);
    }
    if (check(p->saved, FALSE) == 1) DeleteFileW(p->saved);
    for (size_t i = COUNT(directories); i-- > 1;) {
        if (join(item, p->backup, directories[i])) RemoveDirectoryW(item);
    }
    return RemoveDirectoryW(p->backup);
}

ACTION(ApertureBackup) {
    Paths p;
    if (!get_paths(msi, &p) || !CreateDirectoryW(p.backup, NULL)) return ERROR_INSTALL_FAILURE;
    if (!transfer(&p, FALSE)) {
        message(msi, L"Aperture: backup failed before modifying the application.");
        discard(&p);
        return ERROR_INSTALL_FAILURE;
    }
    message(msi, L"Aperture: backup is ready.");
    return ERROR_SUCCESS;
}

ACTION(ApertureRestore) {
    Paths p;
    if (!get_paths(msi, &p)) return ERROR_INSTALL_FAILURE;
    if (check(p.backup, TRUE) == 0) return ERROR_SUCCESS;
    if (!transfer(&p, TRUE)) {
        message(msi, L"Aperture: recovery incomplete. Retaining the backup.");
        message(msi, p.backup);
        return ERROR_INSTALL_FAILURE;
    }
    message(msi, L"Aperture: restored any missing files.");
    if (!discard(&p)) message(msi, p.backup);
    return ERROR_SUCCESS;
}

ACTION(ApertureCommit) {
    Paths p;
    // A cleanup warning should never undo an otherwise successful install.
    if (get_paths(msi, &p) && !discard(&p)) message(msi, p.backup);
    return ERROR_SUCCESS;
}
