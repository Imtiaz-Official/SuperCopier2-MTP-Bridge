#pragma once

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <objbase.h>

#include <string>
#include <vector>

inline bool isMtpDriveMounted(wchar_t driveLetter = L'M') {
    wchar_t root[4] = { driveLetter, L':', L'\\', 0 };
    DWORD attr = GetFileAttributesW(root);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

inline bool isWpdStorageRootParsingPath(const std::wstring& parsing) {
    // Example: ::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\\?\usb#...#\SID-{10001,,242403471360}
    size_t sidPos = parsing.rfind(L"\\SID-{");
    if (sidPos == std::wstring::npos) return false;
    // Storage root if there is no '\' after "\SID-{"
    size_t afterSid = parsing.find(L'\\', sidPos + 1);
    return afterSid == std::wstring::npos;
}

inline bool tryMapShellItemToPath(IShellItem* psi, std::wstring& outPath, wchar_t driveLetter = L'M') {
    if (!psi) return false;

    PWSTR fsPath = nullptr;
    if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &fsPath)) && fsPath && *fsPath) {
        outPath = fsPath;
        CoTaskMemFree(fsPath);
        return true;
    }
    if (fsPath) CoTaskMemFree(fsPath);

    PWSTR parsing = nullptr;
    if (FAILED(psi->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) || !parsing) {
        return false;
    }
    std::wstring parseStr(parsing);
    CoTaskMemFree(parsing);

    // Must be under a WPD/USB portable device storage root
    if (parseStr.find(L"\\SID-{") == std::wstring::npos) {
        return false;
    }
    if (!isMtpDriveMounted(driveLetter)) {
        return false;
    }

    if (isWpdStorageRootParsingPath(parseStr)) {
        outPath = std::wstring(1, driveLetter) + L":\\";
        return true;
    }

    std::vector<std::wstring> segments;
    IShellItem* cur = psi;
    cur->AddRef();

    bool foundRoot = false;
    for (int depth = 0; depth < 64; ++depth) {
        PWSTR segName = nullptr;
        if (FAILED(cur->GetDisplayName(SIGDN_NORMALDISPLAY, &segName)) || !segName) {
            if (segName) CoTaskMemFree(segName);
            break;
        }
        segments.push_back(segName);
        CoTaskMemFree(segName);

        IShellItem* parent = nullptr;
        if (FAILED(cur->GetParent(&parent)) || !parent) {
            break;
        }
        cur->Release();
        cur = parent;

        PWSTR pParse = nullptr;
        if (SUCCEEDED(cur->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &pParse)) && pParse) {
            std::wstring pStr(pParse);
            CoTaskMemFree(pParse);
            if (isWpdStorageRootParsingPath(pStr)) {
                foundRoot = true;
                break;
            }
        } else if (pParse) {
            CoTaskMemFree(pParse);
        }
    }
    cur->Release();

    if (!foundRoot) return false;

    std::wstring mapped = std::wstring(1, driveLetter) + L":";
    for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
        mapped += L"\\";
        mapped += *it;
    }
    outPath = mapped;
    return true;
}

inline bool tryMapPidlToPath(LPCITEMIDLIST pidl, std::wstring& outPath, wchar_t driveLetter = L'M') {
    if (!pidl) return false;
    wchar_t buf[MAX_PATH]{};
    if (SHGetPathFromIDListW(pidl, buf) && buf[0]) {
        outPath = buf;
        return true;
    }
    IShellItem* psi = nullptr;
    if (FAILED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&psi))) || !psi) {
        return false;
    }
    bool ok = tryMapShellItemToPath(psi, outPath, driveLetter);
    psi->Release();
    return ok;
}

inline bool extractSourcesFromDataObject(IDataObject* pDO, std::vector<std::wstring>& outPaths, bool& outUsedMtp, wchar_t driveLetter = L'M') {
    outPaths.clear();
    outUsedMtp = false;
    if (!pDO) return false;

    // 1. Standard CF_HDROP
    FORMATETC fmtDrop = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM stgDrop{};
    if (SUCCEEDED(pDO->GetData(&fmtDrop, &stgDrop))) {
        HDROP hDrop = (HDROP)GlobalLock(stgDrop.hGlobal);
        if (hDrop) {
            UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring fn(len + 1, L'\0');
                    if (DragQueryFileW(hDrop, i, &fn[0], len + 1)) {
                        fn.resize(wcslen(fn.c_str()));
                        outPaths.push_back(fn);
                    }
                }
            }
            GlobalUnlock(stgDrop.hGlobal);
        }
        ReleaseStgMedium(&stgDrop);
        if (!outPaths.empty()) return true;
    }

    // 2. Fallback: CFSTR_SHELLIDLIST (MTP / Virtual Shell Items)
    static UINT cfShellIdList = RegisterClipboardFormatW(CFSTR_SHELLIDLIST);
    FORMATETC fmtIda = { (CLIPFORMAT)cfShellIdList, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM stgIda{};
    if (SUCCEEDED(pDO->GetData(&fmtIda, &stgIda))) {
        const CIDA* cida = (const CIDA*)GlobalLock(stgIda.hGlobal);
        if (cida && cida->cidl > 0) {
            LPCITEMIDLIST parentPidl = (LPCITEMIDLIST)((const BYTE*)cida + cida->aoffset[0]);
            for (UINT i = 0; i < cida->cidl; ++i) {
                LPCITEMIDLIST childPidl = (LPCITEMIDLIST)((const BYTE*)cida + cida->aoffset[1 + i]);
                PIDLIST_ABSOLUTE fullPidl = ILCombine(parentPidl, childPidl);
                if (fullPidl) {
                    std::wstring mapped;
                    if (tryMapPidlToPath(fullPidl, mapped, driveLetter)) {
                        outPaths.push_back(mapped);
                        outUsedMtp = true;
                    }
                    ILFree(fullPidl);
                }
            }
        }
        GlobalUnlock(stgIda.hGlobal);
        ReleaseStgMedium(&stgIda);
    }

    return !outPaths.empty();
}
