#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include "adb_backend.h"

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <servprov.h>
#include <exdisp.h>
#include <shlwapi.h>
#include <sddl.h>
#include <objbase.h>
#include <initguid.h>
#include <portabledeviceapi.h>
#include <portabledevice.h>
#include <propvarutil.h>

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <thread>
#include <memory>

#include "mtp_shell_map.h"
#include "sc2_ipc.h"

#pragma push_macro("_ReadWriteBarrier")
#undef _ReadWriteBarrier
extern "C" inline void _ReadWriteBarrier(void) { __asm__ __volatile__("" ::: "memory"); }
#include <winfsp/winfsp.h>
#pragma pop_macro("_ReadWriteBarrier")

#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_BUFFER_OVERFLOW
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_END_OF_FILE
#define STATUS_END_OF_FILE ((NTSTATUS)0xC0000011L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef STATUS_OBJECT_NAME_COLLISION
#define STATUS_OBJECT_NAME_COLLISION ((NTSTATUS)0xC0000035L)
#endif
#ifndef STATUS_OBJECT_PATH_NOT_FOUND
#define STATUS_OBJECT_PATH_NOT_FOUND ((NTSTATUS)0xC000003AL)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_NOT_A_DIRECTORY
#define STATUS_NOT_A_DIRECTORY ((NTSTATUS)0xC0000103L)
#endif
#ifndef STATUS_DIRECTORY_NOT_EMPTY
#define STATUS_DIRECTORY_NOT_EMPTY ((NTSTATUS)0xC0000101L)
#endif
#ifndef STATUS_FILE_IS_A_DIRECTORY
#define STATUS_FILE_IS_A_DIRECTORY ((NTSTATUS)0xC00000BAL)
#endif

typedef NTSTATUS (*PFN_FspFileSystemCreate)(PWSTR, const FSP_FSCTL_VOLUME_PARAMS*, const FSP_FILE_SYSTEM_INTERFACE*, FSP_FILE_SYSTEM**);
typedef VOID (*PFN_FspFileSystemDelete)(FSP_FILE_SYSTEM*);
typedef NTSTATUS (*PFN_FspFileSystemSetMountPoint)(FSP_FILE_SYSTEM*, PWSTR);
typedef VOID (*PFN_FspFileSystemRemoveMountPoint)(FSP_FILE_SYSTEM*);
typedef NTSTATUS (*PFN_FspFileSystemStartDispatcher)(FSP_FILE_SYSTEM*, ULONG);
typedef VOID (*PFN_FspFileSystemStopDispatcher)(FSP_FILE_SYSTEM*);
typedef BOOLEAN (*PFN_FspFileSystemAddDirInfo)(FSP_FSCTL_DIR_INFO*, PVOID, ULONG, PULONG);
typedef VOID (*PFN_FspFileSystemSetOperationGuardStrategyF)(FSP_FILE_SYSTEM*, FSP_FILE_SYSTEM_OPERATION_GUARD_STRATEGY);

static PFN_FspFileSystemCreate pFspFileSystemCreate = nullptr;
static PFN_FspFileSystemDelete pFspFileSystemDelete = nullptr;
static PFN_FspFileSystemSetMountPoint pFspFileSystemSetMountPoint = nullptr;
static PFN_FspFileSystemRemoveMountPoint pFspFileSystemRemoveMountPoint = nullptr;
static PFN_FspFileSystemStartDispatcher pFspFileSystemStartDispatcher = nullptr;
static PFN_FspFileSystemStopDispatcher pFspFileSystemStopDispatcher = nullptr;
static PFN_FspFileSystemAddDirInfo pFspFileSystemAddDirInfo = nullptr;
static PFN_FspFileSystemSetOperationGuardStrategyF pFspFileSystemSetOperationGuardStrategyF = nullptr;

static bool loadWinFsp() {
    PVOID mod = nullptr;
    NTSTATUS st = FspLoad(&mod);
    if (st != STATUS_SUCCESS || !mod) {
        std::fwprintf(stderr, L"[MTPDrive] FspLoad failed: 0x%08X\n", (unsigned)st);
        return false;
    }
    HMODULE h = (HMODULE)mod;
    pFspFileSystemCreate = (PFN_FspFileSystemCreate)GetProcAddress(h, "FspFileSystemCreate");
    pFspFileSystemDelete = (PFN_FspFileSystemDelete)GetProcAddress(h, "FspFileSystemDelete");
    pFspFileSystemSetMountPoint = (PFN_FspFileSystemSetMountPoint)GetProcAddress(h, "FspFileSystemSetMountPoint");
    pFspFileSystemRemoveMountPoint = (PFN_FspFileSystemRemoveMountPoint)GetProcAddress(h, "FspFileSystemRemoveMountPoint");
    pFspFileSystemStartDispatcher = (PFN_FspFileSystemStartDispatcher)GetProcAddress(h, "FspFileSystemStartDispatcher");
    pFspFileSystemStopDispatcher = (PFN_FspFileSystemStopDispatcher)GetProcAddress(h, "FspFileSystemStopDispatcher");
    pFspFileSystemAddDirInfo = (PFN_FspFileSystemAddDirInfo)GetProcAddress(h, "FspFileSystemAddDirInfo");
    pFspFileSystemSetOperationGuardStrategyF = (PFN_FspFileSystemSetOperationGuardStrategyF)GetProcAddress(h, "FspFileSystemSetOperationGuardStrategyF");
    return pFspFileSystemCreate && pFspFileSystemDelete && pFspFileSystemSetMountPoint &&
           pFspFileSystemRemoveMountPoint && pFspFileSystemStartDispatcher &&
           pFspFileSystemStopDispatcher && pFspFileSystemAddDirInfo &&
           pFspFileSystemSetOperationGuardStrategyF;
}

static std::wstring toLowerW(const std::wstring& s) {
    std::wstring out = s;
    if (!out.empty()) {
        CharLowerBuffW(&out[0], (DWORD)out.size());
    }
    return out;
}

static std::wstring normalizeWinPath(const wchar_t* path) {
    if (!path || !*path) return L"\\";
    std::wstring s(path);
    for (wchar_t& c : s) {
        if (c == L'/') c = L'\\';
    }
    if (s.front() != L'\\') s.insert(s.begin(), L'\\');
    while (s.size() > 1 && s.back() == L'\\') s.pop_back();
    return s;
}

static std::vector<std::wstring> splitPath(const std::wstring& normPath) {
    std::vector<std::wstring> parts;
    size_t i = 0;
    while (i < normPath.size()) {
        while (i < normPath.size() && normPath[i] == L'\\') i++;
        if (i >= normPath.size()) break;
        size_t j = i;
        while (j < normPath.size() && normPath[j] != L'\\') j++;
        parts.push_back(normPath.substr(i, j - i));
        i = j;
    }
    return parts;
}

static std::wstring parentOf(const std::wstring& normPath) {
    if (normPath == L"\\") return L"\\";
    size_t pos = normPath.find_last_of(L'\\');
    if (pos == 0 || pos == std::wstring::npos) return L"\\";
    return normPath.substr(0, pos);
}

static std::wstring baseNameOf(const std::wstring& normPath) {
    if (normPath == L"\\") return L"";
    size_t pos = normPath.find_last_of(L'\\');
    if (pos == std::wstring::npos) return normPath;
    return normPath.substr(pos + 1);
}

struct MtpNode {
    std::wstring objId;
    std::wstring parentObjId;
    std::wstring name;
    std::wstring normPath;
    bool isDir = false;
    uint64_t size = 0;
    uint64_t writeTime = 0;
    uint64_t indexNumber = 1;
    bool childrenLoaded = false;
    uint64_t childrenTick = 0;
    std::vector<std::wstring> childKeys;
};

struct MtpFileCtx {
    std::wstring normPath;
    std::wstring objId;
    bool isDir = false;
    bool useAdb = false;
    uint64_t size = 0;
    uint64_t writeTime = 0;
    uint64_t indexNumber = 1;

    // WPD read state
    IStream* readStream = nullptr;
    uint64_t streamPos = 0;

    // ADB read state (independent socket per open file)
    std::unique_ptr<std::mutex> adbIoMtx;
    std::unique_ptr<adb::RecvStream> adbRecv;

    // Write staging state
    bool isWrite = false;
    bool dirtyWrite = false;
    std::wstring tempWritePath;
    HANDLE hTempWrite = INVALID_HANDLE_VALUE;
};

static PSECURITY_DESCRIPTOR g_worldSD = nullptr;
static ULONG g_worldSDSize = 0;
static FSP_FILE_SYSTEM* g_fs = nullptr;
static MtpFileCtx* g_activeReadCtx = nullptr;
static std::atomic<bool> g_running{true};
static std::atomic<uint64_t> g_tempCounter{1};
static std::atomic<uint64_t> g_nextInode{2};
static wchar_t g_driveLetter = L'M';
static std::atomic<bool> g_useAdb{false};

// ---------------- Fast ADB Backend (Primary when ADB device present) ----------------

class AdbBackend {
public:
    std::mutex cacheMtx;
    struct CachedDir {
        uint64_t tick = 0;
        std::vector<adb::DirEntry> entries;
        std::unordered_map<std::wstring, adb::DirEntry> byLower;
    };
    std::unordered_map<std::wstring, CachedDir> dirCache;
    uint64_t volTick = 0;
    uint64_t totalCap = 225ULL * 1024 * 1024 * 1024;
    uint64_t freeCap = 128ULL * 1024 * 1024 * 1024;

    void invalidateDir(const std::wstring& normDir) {
        std::lock_guard<std::mutex> lk(cacheMtx);
        dirCache.erase(toLowerW(normDir));
    }

    void getVolumeSizes(uint64_t& outTotal, uint64_t& outFree) {
        uint64_t now = GetTickCount64();
        {
            std::lock_guard<std::mutex> lk(cacheMtx);
            if (volTick && (now - volTick) < 10000) {
                outTotal = totalCap;
                outFree = freeCap;
                return;
            }
        }
        std::string dfOut;
        if (adb::runExecCommand("df -k /sdcard 2>/dev/null", dfOut)) {
            // Parse last line: Filesystem 1K-blocks Used Available Use% Mounted
            size_t lastNl = dfOut.find_last_not_of("\r\n");
            if (lastNl != std::string::npos) {
                size_t lineStart = dfOut.rfind('\n', lastNl);
                std::string line = (lineStart == std::string::npos) ? dfOut.substr(0, lastNl + 1) : dfOut.substr(lineStart + 1, lastNl - lineStart);
                unsigned long long blocks = 0, used = 0, avail = 0;
                char fsname[128]{};
                if (sscanf(line.c_str(), "%127s %llu %llu %llu", fsname, &blocks, &used, &avail) == 4 && blocks > 0) {
                    std::lock_guard<std::mutex> lk(cacheMtx);
                    totalCap = blocks * 1024ULL;
                    freeCap = avail * 1024ULL;
                    volTick = now;
                }
            }
        }
        std::lock_guard<std::mutex> lk(cacheMtx);
        outTotal = totalCap;
        outFree = freeCap;
    }

    bool listDirCached(const std::wstring& normDir, std::vector<adb::DirEntry>& outEntries) {
        std::wstring key = toLowerW(normDir);
        uint64_t now = GetTickCount64();
        {
            std::lock_guard<std::mutex> lk(cacheMtx);
            auto it = dirCache.find(key);
            if (it != dirCache.end() && (now - it->second.tick) < 2500) {
                outEntries = it->second.entries;
                return true;
            }
        }

        std::string remoteDir = adb::winNormToSdcardUtf8(normDir);
        std::vector<adb::DirEntry> fresh;
        if (!adb::listDirectory(remoteDir, fresh)) {
            return false;
        }

        CachedDir cd;
        cd.tick = GetTickCount64();
        cd.entries = fresh;
        for (const auto& e : fresh) {
            cd.byLower[toLowerW(e.name)] = e;
        }
        {
            std::lock_guard<std::mutex> lk(cacheMtx);
            dirCache[key] = std::move(cd);
        }
        outEntries = std::move(fresh);
        return true;
    }

    bool resolvePath(const std::wstring& normPath, MtpNode& outNode) {
        if (normPath == L"\\") {
            outNode = MtpNode{};
            outNode.normPath = L"\\";
            outNode.name = L"";
            outNode.isDir = true;
            outNode.indexNumber = 1;
            FILETIME ft{};
            GetSystemTimeAsFileTime(&ft);
            ULARGE_INTEGER ui{};
            ui.LowPart = ft.dwLowDateTime;
            ui.HighPart = ft.dwHighDateTime;
            outNode.writeTime = ui.QuadPart;
            return true;
        }

        // Fast path: check parent dir cache first
        std::wstring pDir = parentOf(normPath);
        std::wstring base = baseNameOf(normPath);
        std::wstring pKey = toLowerW(pDir);
        std::wstring bKey = toLowerW(base);

        {
            std::lock_guard<std::mutex> lk(cacheMtx);
            auto it = dirCache.find(pKey);
            if (it != dirCache.end() && (GetTickCount64() - it->second.tick) < 2500) {
                auto eit = it->second.byLower.find(bKey);
                if (eit == it->second.byLower.end()) return false;
                outNode = MtpNode{};
                outNode.normPath = normPath;
                outNode.name = eit->second.name;
                outNode.isDir = eit->second.isDir;
                outNode.size = eit->second.size;
                outNode.writeTime = eit->second.writeTime;
                outNode.indexNumber = eit->second.ino;
                return true;
            }
        }

        // Populate parent directory cache via LIS2 (resolves case-insensitively!)
        std::vector<adb::DirEntry> entries;
        if (listDirCached(pDir, entries)) {
            std::lock_guard<std::mutex> lk(cacheMtx);
            auto it = dirCache.find(pKey);
            if (it != dirCache.end()) {
                auto eit = it->second.byLower.find(bKey);
                if (eit == it->second.byLower.end()) return false;
                outNode = MtpNode{};
                outNode.normPath = (pDir == L"\\") ? (L"\\" + eit->second.name) : (pDir + L"\\" + eit->second.name);
                outNode.name = eit->second.name;
                outNode.isDir = eit->second.isDir;
                outNode.size = eit->second.size;
                outNode.writeTime = eit->second.writeTime;
                outNode.indexNumber = eit->second.ino;
                return true;
            }
        }

        // Direct STA2 fallback
        adb::StatInfo st;
        if (adb::statPath(adb::winNormToSdcardUtf8(normPath), st) && st.exists) {
            outNode = MtpNode{};
            outNode.normPath = normPath;
            outNode.name = base;
            outNode.isDir = st.isDir;
            outNode.size = st.size;
            outNode.writeTime = st.writeTime;
            outNode.indexNumber = st.ino;
            return true;
        }
        return false;
    }
};

static AdbBackend g_adb;

// ---------------- WPD Backend (Fallback when ADB is not connected) ----------------

class WpdBackend {
public:
    std::mutex mtx;
    IPortableDevice* device = nullptr;
    IPortableDeviceContent* content = nullptr;
    IPortableDeviceProperties* props = nullptr;
    IPortableDeviceResources* resources = nullptr;

    std::wstring deviceId;
    std::wstring deviceFriendlyName;
    std::wstring storageObjId;
    std::wstring storageName;
    uint64_t totalCapacity = 64ULL * 1024 * 1024 * 1024;
    uint64_t freeSpace = 32ULL * 1024 * 1024 * 1024;

    std::unordered_map<std::wstring, MtpNode> nodes;

    static uint64_t nowFileTime() {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        ULARGE_INTEGER ui{};
        ui.LowPart = ft.dwLowDateTime;
        ui.HighPart = ft.dwHighDateTime;
        return ui.QuadPart;
    }

    static uint64_t variantDateToFileTime(const PROPVARIANT& pv) {
        if (pv.vt == VT_DATE) {
            SYSTEMTIME st{};
            if (VariantTimeToSystemTime(pv.date, &st)) {
                FILETIME ft{};
                if (SystemTimeToFileTime(&st, &ft)) {
                    ULARGE_INTEGER ui{};
                    ui.LowPart = ft.dwLowDateTime;
                    ui.HighPart = ft.dwHighDateTime;
                    return ui.QuadPart;
                }
            }
        } else if (pv.vt == VT_FILETIME) {
            ULARGE_INTEGER ui{};
            ui.LowPart = pv.filetime.dwLowDateTime;
            ui.HighPart = pv.filetime.dwHighDateTime;
            return ui.QuadPart;
        }
        return nowFileTime();
    }

    void closeLocked() {
        if (g_activeReadCtx) {
            g_activeReadCtx->readStream = nullptr;
            g_activeReadCtx = nullptr;
        }
        if (resources) { resources->Release(); resources = nullptr; }
        if (props) { props->Release(); props = nullptr; }
        if (content) { content->Release(); content = nullptr; }
        if (device) { device->Close(); device->Release(); device = nullptr; }
        nodes.clear();
        storageObjId.clear();
    }

    bool ensureConnectedLocked() {
        if (device && content && props && resources && !storageObjId.empty()) {
            return true;
        }
        closeLocked();

        IPortableDeviceManager* mgr = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_PortableDeviceManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mgr));
        if (FAILED(hr) || !mgr) return false;

        DWORD count = 0;
        mgr->GetDevices(nullptr, &count);
        if (count == 0) {
            mgr->Release();
            return false;
        }
        std::vector<PWSTR> ids(count, nullptr);
        hr = mgr->GetDevices(ids.data(), &count);
        if (FAILED(hr) || count == 0 || !ids[0]) {
            mgr->Release();
            return false;
        }
        deviceId = ids[0];

        DWORD nameLen = 0;
        mgr->GetDeviceFriendlyName(deviceId.c_str(), nullptr, &nameLen);
        if (nameLen > 0) {
            std::wstring fn(nameLen, L'\0');
            if (SUCCEEDED(mgr->GetDeviceFriendlyName(deviceId.c_str(), &fn[0], &nameLen))) {
                if (!fn.empty() && fn.back() == L'\0') fn.pop_back();
                deviceFriendlyName = fn;
            }
        }
        for (DWORD i = 0; i < count; ++i) {
            if (ids[i]) CoTaskMemFree(ids[i]);
        }
        mgr->Release();

        IPortableDeviceValues* clientInfo = nullptr;
        hr = CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&clientInfo));
        if (FAILED(hr) || !clientInfo) return false;
        clientInfo->SetStringValue(WPD_CLIENT_NAME, L"UltracopierMTPBridge");
        clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_MAJOR_VERSION, 1);
        clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_MINOR_VERSION, 0);
        clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_REVISION, 0);
        clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_SECURITY_QUALITY_OF_SERVICE, SECURITY_IMPERSONATION);

        hr = CoCreateInstance(CLSID_PortableDeviceFTM, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&device));
        if (FAILED(hr) || !device) {
            clientInfo->Release();
            return false;
        }
        hr = device->Open(deviceId.c_str(), clientInfo);
        clientInfo->Release();
        if (FAILED(hr)) {
            closeLocked();
            return false;
        }

        if (FAILED(device->Content(&content)) || !content ||
            FAILED(content->Properties(&props)) || !props ||
            FAILED(content->Transfer(&resources)) || !resources) {
            closeLocked();
            return false;
        }

        IEnumPortableDeviceObjectIDs* enumIds = nullptr;
        hr = content->EnumObjects(0, WPD_DEVICE_OBJECT_ID, nullptr, &enumIds);
        if (FAILED(hr) || !enumIds) {
            closeLocked();
            return false;
        }

        IPortableDeviceKeyCollection* keys = nullptr;
        CoCreateInstance(CLSID_PortableDeviceKeyCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&keys));
        if (keys) {
            keys->Add(WPD_OBJECT_NAME);
            keys->Add(WPD_STORAGE_CAPACITY);
            keys->Add(WPD_STORAGE_FREE_SPACE_IN_BYTES);
        }

        PWSTR childId = nullptr;
        ULONG fetched = 0;
        while (enumIds->Next(1, &childId, &fetched) == S_OK && fetched == 1) {
            if (storageObjId.empty()) {
                storageObjId = childId;
                storageName = L"Internal shared storage";
                if (keys) {
                    IPortableDeviceValues* vals = nullptr;
                    if (SUCCEEDED(props->GetValues(childId, keys, &vals)) && vals) {
                        PWSTR sname = nullptr;
                        if (SUCCEEDED(vals->GetStringValue(WPD_OBJECT_NAME, &sname)) && sname) {
                            storageName = sname;
                            CoTaskMemFree(sname);
                        }
                        ULONGLONG cap = 0, fr = 0;
                        if (SUCCEEDED(vals->GetUnsignedLargeIntegerValue(WPD_STORAGE_CAPACITY, &cap)) && cap > 0)
                            totalCapacity = cap;
                        if (SUCCEEDED(vals->GetUnsignedLargeIntegerValue(WPD_STORAGE_FREE_SPACE_IN_BYTES, &fr)))
                            freeSpace = fr;
                        vals->Release();
                    }
                }
            }
            CoTaskMemFree(childId);
        }
        if (keys) keys->Release();
        enumIds->Release();

        if (storageObjId.empty()) {
            closeLocked();
            return false;
        }

        MtpNode root;
        root.objId = storageObjId;
        root.parentObjId = WPD_DEVICE_OBJECT_ID;
        root.name = storageName;
        root.normPath = L"\\";
        root.isDir = true;
        root.size = 0;
        root.writeTime = nowFileTime();
        root.indexNumber = 1;
        root.childrenLoaded = false;
        nodes[L"\\"] = root;

        std::wprintf(L"[MTPDrive] WPD connected to %ls (%ls)\n", deviceFriendlyName.c_str(), storageName.c_str());
        fflush(stdout);
        return true;
    }

    bool loadChildrenLocked(const std::wstring& dirKey, bool force = false) {
        auto it = nodes.find(dirKey);
        if (it == nodes.end() || !it->second.isDir) return false;
        uint64_t nowTick = GetTickCount64();
        if (!force && it->second.childrenLoaded && (nowTick - it->second.childrenTick) < 3000) {
            return true;
        }

        if (!ensureConnectedLocked()) return false;
        it = nodes.find(dirKey);
        if (it == nodes.end()) return false;

        std::wstring dirObjId = it->second.objId;
        std::wstring dirNormPath = it->second.normPath;

        for (const auto& oldChildKey : it->second.childKeys) {
            auto cit = nodes.find(oldChildKey);
            if (cit != nodes.end() && !cit->second.isDir) {
                nodes.erase(cit);
            }
        }
        it->second.childKeys.clear();

        IEnumPortableDeviceObjectIDs* enumIds = nullptr;
        HRESULT hr = content->EnumObjects(0, dirObjId.c_str(), nullptr, &enumIds);
        if (FAILED(hr) || !enumIds) {
            return false;
        }

        IPortableDeviceKeyCollection* keys = nullptr;
        CoCreateInstance(CLSID_PortableDeviceKeyCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&keys));
        if (keys) {
            keys->Add(WPD_OBJECT_NAME);
            keys->Add(WPD_OBJECT_ORIGINAL_FILE_NAME);
            keys->Add(WPD_OBJECT_SIZE);
            keys->Add(WPD_OBJECT_CONTENT_TYPE);
            keys->Add(WPD_OBJECT_DATE_MODIFIED);
        }

        std::vector<std::wstring> newChildKeys;
        PWSTR batch[64]{};
        ULONG fetched = 0;
        while (enumIds->Next(64, batch, &fetched) == S_OK || fetched > 0) {
            for (ULONG i = 0; i < fetched; ++i) {
                PWSTR cid = batch[i];
                if (!cid) continue;

                MtpNode child;
                child.objId = cid;
                child.parentObjId = dirObjId;
                child.writeTime = nowFileTime();

                if (keys) {
                    IPortableDeviceValues* vals = nullptr;
                    if (SUCCEEDED(props->GetValues(cid, keys, &vals)) && vals) {
                        PWSTR origName = nullptr;
                        if (SUCCEEDED(vals->GetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, &origName)) && origName && *origName) {
                            child.name = origName;
                        }
                        if (origName) CoTaskMemFree(origName);
                        if (child.name.empty()) {
                            PWSTR objName = nullptr;
                            if (SUCCEEDED(vals->GetStringValue(WPD_OBJECT_NAME, &objName)) && objName) {
                                child.name = objName;
                            }
                            if (objName) CoTaskMemFree(objName);
                        }

                        GUID ctype{};
                        if (SUCCEEDED(vals->GetGuidValue(WPD_OBJECT_CONTENT_TYPE, &ctype))) {
                            if (IsEqualGUID(ctype, WPD_CONTENT_TYPE_FOLDER) ||
                                IsEqualGUID(ctype, WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT)) {
                                child.isDir = true;
                            }
                        }

                        ULONGLONG sz = 0;
                        if (SUCCEEDED(vals->GetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, &sz))) {
                            child.size = sz;
                        }

                        PROPVARIANT pv{};
                        PropVariantInit(&pv);
                        if (SUCCEEDED(vals->GetValue(WPD_OBJECT_DATE_MODIFIED, &pv))) {
                            child.writeTime = variantDateToFileTime(pv);
                            PropVariantClear(&pv);
                        }
                        vals->Release();
                    }
                }
                CoTaskMemFree(cid);

                if (!child.name.empty()) {
                    child.normPath = (dirNormPath == L"\\") ? (L"\\" + child.name) : (dirNormPath + L"\\" + child.name);
                    std::wstring cKey = toLowerW(child.normPath);
                    auto existing = nodes.find(cKey);
                    if (existing != nodes.end()) {
                        child.indexNumber = existing->second.indexNumber;
                        if (child.isDir && existing->second.isDir) {
                            child.childrenLoaded = existing->second.childrenLoaded;
                            child.childrenTick = existing->second.childrenTick;
                            child.childKeys = existing->second.childKeys;
                        }
                    } else {
                        child.indexNumber = g_nextInode.fetch_add(1);
                    }
                    nodes[cKey] = child;
                    newChildKeys.push_back(cKey);
                }
            }
            if (fetched == 0) break;
            fetched = 0;
        }
        if (keys) keys->Release();
        enumIds->Release();

        it = nodes.find(dirKey);
        if (it != nodes.end()) {
            it->second.childKeys = std::move(newChildKeys);
            it->second.childrenLoaded = true;
            it->second.childrenTick = GetTickCount64();
        }
        return true;
    }

    bool resolvePathLocked(const std::wstring& normPath, MtpNode& outNode) {
        if (!ensureConnectedLocked()) return false;
        std::wstring key = toLowerW(normPath);
        if (normPath == L"\\") {
            auto it = nodes.find(key);
            if (it != nodes.end()) {
                outNode = it->second;
                return true;
            }
        }
        auto parts = splitPath(normPath);
        std::wstring curPath = L"\\";
        for (size_t i = 0; i < parts.size(); ++i) {
            std::wstring curKey = toLowerW(curPath);
            if (!loadChildrenLocked(curKey, false)) return false;
            curPath = (curPath == L"\\") ? (L"\\" + parts[i]) : (curPath + L"\\" + parts[i]);
            auto nit = nodes.find(toLowerW(curPath));
            if (nit == nodes.end()) return false;
            if (i + 1 < parts.size() && !nit->second.isDir) return false;
        }
        auto it = nodes.find(key);
        if (it == nodes.end()) return false;
        outNode = it->second;
        return true;
    }

    void invalidateDirLocked(const std::wstring& dirNormPath) {
        auto it = nodes.find(toLowerW(dirNormPath));
        if (it != nodes.end()) {
            it->second.childrenLoaded = false;
            it->second.childrenTick = 0;
        }
    }
};

static WpdBackend g_wpd;

struct ThreadComGuard {
    bool init = false;
    ThreadComGuard() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        init = SUCCEEDED(hr);
    }
    ~ThreadComGuard() {
        if (init) CoUninitialize();
    }
};

static void ensureThreadCom() {
    thread_local ThreadComGuard guard;
    (void)guard;
}

static bool activeBackendIsAdb() {
    static std::mutex checkMtx;
    static uint64_t lastTick = 0;
    uint64_t now = GetTickCount64();
    if (g_useAdb.load() && (now - lastTick) < 3000) return true;
    if (!g_useAdb.load() && lastTick != 0 && (now - lastTick) < 3000) return false;

    std::lock_guard<std::mutex> lk(checkMtx);
    now = GetTickCount64();
    if (lastTick == 0 || (now - lastTick) >= 3000) {
        bool ok = adb::isDeviceConnected();
        g_useAdb = ok;
        lastTick = now;
    }
    return g_useAdb.load();
}

static void fillFileInfo(const MtpNode& node, FSP_FSCTL_FILE_INFO* fi) {
    std::memset(fi, 0, sizeof(*fi));
    fi->FileAttributes = node.isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    fi->FileSize = node.isDir ? 0 : node.size;
    fi->AllocationSize = node.isDir ? 0 : ((node.size + 4095ULL) & ~4095ULL);
    fi->CreationTime = node.writeTime;
    fi->LastAccessTime = node.writeTime;
    fi->LastWriteTime = node.writeTime;
    fi->ChangeTime = node.writeTime;
    fi->IndexNumber = node.indexNumber;
}

static void fillCtxFileInfo(const MtpFileCtx* ctx, FSP_FSCTL_FILE_INFO* fi) {
    std::memset(fi, 0, sizeof(*fi));
    fi->FileAttributes = ctx->isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    fi->FileSize = ctx->isDir ? 0 : ctx->size;
    fi->AllocationSize = ctx->isDir ? 0 : ((ctx->size + 4095ULL) & ~4095ULL);
    fi->CreationTime = ctx->writeTime;
    fi->LastAccessTime = ctx->writeTime;
    fi->LastWriteTime = ctx->writeTime;
    fi->ChangeTime = ctx->writeTime;
    fi->IndexNumber = ctx->indexNumber;
}

static NTSTATUS GetVolumeInfoOp(FSP_FILE_SYSTEM* FileSystem, FSP_FSCTL_VOLUME_INFO* VolumeInfo) {
    (void)FileSystem;
    ensureThreadCom();
    std::memset(VolumeInfo, 0, sizeof(*VolumeInfo));

    if (activeBackendIsAdb()) {
        g_adb.getVolumeSizes(VolumeInfo->TotalSize, VolumeInfo->FreeSize);
        const wchar_t* label = L"Phone USB";
        size_t len = wcslen(label);
        VolumeInfo->VolumeLabelLength = (UINT16)(len * sizeof(wchar_t));
        memcpy(VolumeInfo->VolumeLabel, label, VolumeInfo->VolumeLabelLength);
        return STATUS_SUCCESS;
    }

    std::lock_guard<std::mutex> lock(g_wpd.mtx);
    g_wpd.ensureConnectedLocked();
    VolumeInfo->TotalSize = g_wpd.totalCapacity;
    VolumeInfo->FreeSize = g_wpd.freeSpace;
    const wchar_t* label = L"Phone MTP";
    size_t len = wcslen(label);
    VolumeInfo->VolumeLabelLength = (UINT16)(len * sizeof(wchar_t));
    memcpy(VolumeInfo->VolumeLabel, label, VolumeInfo->VolumeLabelLength);
    return STATUS_SUCCESS;
}

static NTSTATUS GetSecurityByNameOp(FSP_FILE_SYSTEM* FileSystem,
                                    PWSTR FileName, PUINT32 PFileAttributes,
                                    PSECURITY_DESCRIPTOR SecurityDescriptor, SIZE_T* PSecurityDescriptorSize) {
    (void)FileSystem;
    ensureThreadCom();
    std::wstring norm = normalizeWinPath(FileName);

    MtpNode node;
    bool found = false;
    if (activeBackendIsAdb()) {
        found = g_adb.resolvePath(norm, node);
    } else {
        std::lock_guard<std::mutex> lock(g_wpd.mtx);
        found = g_wpd.resolvePathLocked(norm, node);
    }
    if (!found) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (PFileAttributes) {
        *PFileAttributes = node.isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    }
    if (PSecurityDescriptorSize) {
        if (!SecurityDescriptor) {
            *PSecurityDescriptorSize = g_worldSDSize;
            return STATUS_SUCCESS;
        }
        if (*PSecurityDescriptorSize < g_worldSDSize) {
            *PSecurityDescriptorSize = g_worldSDSize;
            return STATUS_BUFFER_OVERFLOW;
        }
        *PSecurityDescriptorSize = g_worldSDSize;
        if (g_worldSD) {
            memcpy(SecurityDescriptor, g_worldSD, g_worldSDSize);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS OpenOp(FSP_FILE_SYSTEM* FileSystem,
                       PWSTR FileName, UINT32 CreateOptions, UINT32 GrantedAccess,
                       PVOID* PFileContext, FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    (void)GrantedAccess;
    ensureThreadCom();
    std::wstring norm = normalizeWinPath(FileName);

    MtpNode node;
    bool found = false;
    bool isAdb = activeBackendIsAdb();
    if (isAdb) {
        found = g_adb.resolvePath(norm, node);
    } else {
        std::lock_guard<std::mutex> lock(g_wpd.mtx);
        found = g_wpd.resolvePathLocked(norm, node);
    }
    if (!found) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if ((CreateOptions & FILE_DIRECTORY_FILE) && !node.isDir) {
        return STATUS_NOT_A_DIRECTORY;
    }
    if ((CreateOptions & FILE_NON_DIRECTORY_FILE) && node.isDir) {
        return STATUS_FILE_IS_A_DIRECTORY;
    }
    auto* ctx = new MtpFileCtx();
    ctx->normPath = node.normPath;
    ctx->objId = node.objId;
    ctx->isDir = node.isDir;
    ctx->useAdb = isAdb;
    ctx->size = node.size;
    ctx->writeTime = node.writeTime;
    ctx->indexNumber = node.indexNumber;
    if (isAdb && !node.isDir) {
        ctx->adbIoMtx = std::make_unique<std::mutex>();
    }
    fillFileInfo(node, FileInfo);
    *PFileContext = ctx;
    return STATUS_SUCCESS;
}

static NTSTATUS CreateOp(FSP_FILE_SYSTEM* FileSystem,
                         PWSTR FileName, UINT32 CreateOptions, UINT32 GrantedAccess,
                         UINT32 FileAttributes, PSECURITY_DESCRIPTOR SecurityDescriptor, UINT64 AllocationSize,
                         PVOID* PFileContext, FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    (void)GrantedAccess;
    (void)FileAttributes;
    (void)SecurityDescriptor;
    (void)AllocationSize;
    ensureThreadCom();

    std::wstring norm = normalizeWinPath(FileName);
    if (norm == L"\\") return STATUS_ACCESS_DENIED;
    std::wstring pPath = parentOf(norm);
    std::wstring base = baseNameOf(norm);

    bool isAdb = activeBackendIsAdb();
    if (isAdb) {
        MtpNode parentNode;
        if (!g_adb.resolvePath(pPath, parentNode) || !parentNode.isDir) {
            return STATUS_OBJECT_PATH_NOT_FOUND;
        }
        MtpNode existing;
        if (g_adb.resolvePath(norm, existing)) {
            return STATUS_OBJECT_NAME_COLLISION;
        }
        if (CreateOptions & FILE_DIRECTORY_FILE) {
            std::string cmd = "mkdir -p " + adb::shQuote(adb::winNormToSdcardUtf8(norm));
            std::string out;
            if (!adb::runExecCommand(cmd, out)) return STATUS_ACCESS_DENIED;
            g_adb.invalidateDir(pPath);

            auto* ctx = new MtpFileCtx();
            ctx->normPath = norm;
            ctx->isDir = true;
            ctx->useAdb = true;
            ctx->writeTime = WpdBackend::nowFileTime();
            ctx->indexNumber = g_nextInode.fetch_add(1);
            fillCtxFileInfo(ctx, FileInfo);
            *PFileContext = ctx;
            return STATUS_SUCCESS;
        }
    } else {
        std::lock_guard<std::mutex> lock(g_wpd.mtx);
        MtpNode parentNode;
        if (!g_wpd.resolvePathLocked(pPath, parentNode) || !parentNode.isDir) {
            return STATUS_OBJECT_PATH_NOT_FOUND;
        }
        MtpNode existing;
        if (g_wpd.resolvePathLocked(norm, existing)) {
            return STATUS_OBJECT_NAME_COLLISION;
        }
        if (CreateOptions & FILE_DIRECTORY_FILE) {
            IPortableDeviceValues* vals = nullptr;
            if (FAILED(CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&vals))) || !vals) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            vals->SetStringValue(WPD_OBJECT_PARENT_ID, parentNode.objId.c_str());
            vals->SetStringValue(WPD_OBJECT_NAME, base.c_str());
            vals->SetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, base.c_str());
            vals->SetGuidValue(WPD_OBJECT_CONTENT_TYPE, WPD_CONTENT_TYPE_FOLDER);

            PWSTR newId = nullptr;
            HRESULT hr = g_wpd.content->CreateObjectWithPropertiesOnly(vals, &newId);
            vals->Release();
            if (FAILED(hr) || !newId) {
                return STATUS_ACCESS_DENIED;
            }
            std::wstring objId = newId;
            CoTaskMemFree(newId);
            g_wpd.invalidateDirLocked(pPath);

            auto* ctx = new MtpFileCtx();
            ctx->normPath = norm;
            ctx->objId = objId;
            ctx->isDir = true;
            ctx->useAdb = false;
            ctx->writeTime = WpdBackend::nowFileTime();
            ctx->indexNumber = g_nextInode.fetch_add(1);
            fillCtxFileInfo(ctx, FileInfo);
            *PFileContext = ctx;
            return STATUS_SUCCESS;
        }
    }

    wchar_t tempDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tempDir);
    wchar_t tempFile[MAX_PATH]{};
    swprintf(tempFile, MAX_PATH, L"%lsmtp_drive_%lu_%llu.tmp",
             tempDir, (unsigned long)GetCurrentProcessId(),
             (unsigned long long)g_tempCounter.fetch_add(1));

    HANDLE hTemp = CreateFileW(tempFile, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (hTemp == INVALID_HANDLE_VALUE) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    auto* ctx = new MtpFileCtx();
    ctx->normPath = norm;
    ctx->isDir = false;
    ctx->useAdb = isAdb;
    ctx->size = 0;
    ctx->writeTime = WpdBackend::nowFileTime();
    ctx->indexNumber = g_nextInode.fetch_add(1);
    ctx->isWrite = true;
    ctx->dirtyWrite = true;
    ctx->tempWritePath = tempFile;
    ctx->hTempWrite = hTemp;
    if (isAdb) ctx->adbIoMtx = std::make_unique<std::mutex>();
    fillCtxFileInfo(ctx, FileInfo);
    *PFileContext = ctx;
    return STATUS_SUCCESS;
}

static NTSTATUS OverwriteOp(FSP_FILE_SYSTEM* FileSystem,
                            PVOID FileContext, UINT32 FileAttributes, BOOLEAN ReplaceFileAttributes, UINT64 AllocationSize,
                            FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    (void)FileAttributes;
    (void)ReplaceFileAttributes;
    (void)AllocationSize;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx || ctx->isDir) return STATUS_INVALID_PARAMETER;

    if (ctx->hTempWrite == INVALID_HANDLE_VALUE) {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempDir);
        wchar_t tempFile[MAX_PATH]{};
        swprintf(tempFile, MAX_PATH, L"%lsmtp_drive_%lu_%llu.tmp",
                 tempDir, (unsigned long)GetCurrentProcessId(),
                 (unsigned long long)g_tempCounter.fetch_add(1));
        ctx->hTempWrite = CreateFileW(tempFile, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (ctx->hTempWrite == INVALID_HANDLE_VALUE) return STATUS_INSUFFICIENT_RESOURCES;
        ctx->tempWritePath = tempFile;
    } else {
        SetFilePointer(ctx->hTempWrite, 0, nullptr, FILE_BEGIN);
        SetEndOfFile(ctx->hTempWrite);
    }
    ctx->size = 0;
    ctx->isWrite = true;
    ctx->dirtyWrite = true;
    fillCtxFileInfo(ctx, FileInfo);
    return STATUS_SUCCESS;
}

static NTSTATUS ReadOp(FSP_FILE_SYSTEM* FileSystem,
                       PVOID FileContext, PVOID Buffer, UINT64 Offset, ULONG Length,
                       PULONG PBytesTransferred) {
    (void)FileSystem;
    ensureThreadCom();
    *PBytesTransferred = 0;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx || ctx->isDir) return STATUS_INVALID_PARAMETER;
    if (Offset >= ctx->size) return STATUS_END_OF_FILE;

    if (ctx->hTempWrite != INVALID_HANDLE_VALUE && ctx->dirtyWrite) {
        LARGE_INTEGER li{};
        li.QuadPart = (LONGLONG)Offset;
        if (!SetFilePointerEx(ctx->hTempWrite, li, nullptr, FILE_BEGIN)) return STATUS_UNSUCCESSFUL;
        DWORD br = 0;
        if (!ReadFile(ctx->hTempWrite, Buffer, Length, &br, nullptr)) return STATUS_UNSUCCESSFUL;
        *PBytesTransferred = br;
        return br ? STATUS_SUCCESS : STATUS_END_OF_FILE;
    }

    ULONG maxWant = (ULONG)std::min<uint64_t>(Length, ctx->size - Offset);

    if (ctx->useAdb) {
        if (!ctx->adbIoMtx) return STATUS_UNSUCCESSFUL;
        std::lock_guard<std::mutex> lk(*ctx->adbIoMtx);
        std::string rpath = adb::winNormToSdcardUtf8(ctx->normPath);

        if (!ctx->adbRecv) {
            if (Offset > 2ULL * 1024 * 1024) {
                ULONG got = 0;
                if (!adb::readRangeRandomExec(rpath, Offset, maxWant, (uint8_t*)Buffer, got)) return STATUS_UNSUCCESSFUL;
                *PBytesTransferred = got;
                return got ? STATUS_SUCCESS : STATUS_END_OF_FILE;
            }
            ctx->adbRecv = std::make_unique<adb::RecvStream>();
            if (!ctx->adbRecv->open(rpath)) {
                ctx->adbRecv.reset();
                return STATUS_UNSUCCESSFUL;
            }
        }

        if (Offset != ctx->adbRecv->streamPos) {
            if (Offset > ctx->adbRecv->streamPos && (Offset - ctx->adbRecv->streamPos) <= 2ULL * 1024 * 1024) {
                if (!ctx->adbRecv->skipForward(Offset - ctx->adbRecv->streamPos)) {
                    return STATUS_END_OF_FILE;
                }
            } else if (Offset == 0) {
                if (!ctx->adbRecv->open(rpath)) return STATUS_UNSUCCESSFUL;
            } else {
                ULONG got = 0;
                if (!adb::readRangeRandomExec(rpath, Offset, maxWant, (uint8_t*)Buffer, got)) return STATUS_UNSUCCESSFUL;
                *PBytesTransferred = got;
                return got ? STATUS_SUCCESS : STATUS_END_OF_FILE;
            }
        }

        ULONG got = 0;
        if (!ctx->adbRecv->readNext((uint8_t*)Buffer, maxWant, got)) return STATUS_UNSUCCESSFUL;
        *PBytesTransferred = got;
        return got ? STATUS_SUCCESS : STATUS_END_OF_FILE;
    }

    std::lock_guard<std::mutex> lock(g_wpd.mtx);
    if (!g_wpd.ensureConnectedLocked()) return STATUS_UNSUCCESSFUL;

    auto openStream = [&]() -> bool {
        if (g_activeReadCtx && g_activeReadCtx != ctx && g_activeReadCtx->readStream) {
            g_activeReadCtx->readStream->Release();
            g_activeReadCtx->readStream = nullptr;
            g_activeReadCtx = nullptr;
        }
        if (ctx->readStream) {
            ctx->readStream->Release();
            ctx->readStream = nullptr;
        }
        ctx->streamPos = 0;
        DWORD optSize = 0;
        HRESULT hr = E_FAIL;
        for (int attempt = 0; attempt < 5; ++attempt) {
            hr = g_wpd.resources->GetStream(ctx->objId.c_str(), WPD_RESOURCE_DEFAULT, STGM_READ, &optSize, &ctx->readStream);
            if (SUCCEEDED(hr) && ctx->readStream) {
                g_activeReadCtx = ctx;
                return true;
            }
            if (hr == (HRESULT)0x800700AA) {
                Sleep(60);
                continue;
            }
            break;
        }
        return false;
    };

    if (!ctx->readStream) {
        if (!openStream()) return STATUS_UNSUCCESSFUL;
    }

    if (Offset != ctx->streamPos) {
        LARGE_INTEGER li{};
        li.QuadPart = (LONGLONG)Offset;
        ULARGE_INTEGER newPos{};
        if (FAILED(ctx->readStream->Seek(li, STREAM_SEEK_SET, &newPos)) || newPos.QuadPart != Offset) {
            if (!openStream()) return STATUS_UNSUCCESSFUL;
            uint64_t remaining = Offset;
            std::vector<uint8_t> skipBuf(262144);
            while (remaining > 0) {
                ULONG toSkip = (ULONG)std::min<uint64_t>(remaining, skipBuf.size());
                ULONG skipped = 0;
                HRESULT hr = ctx->readStream->Read(skipBuf.data(), toSkip, &skipped);
                if (FAILED(hr) || skipped == 0) return STATUS_END_OF_FILE;
                remaining -= skipped;
                ctx->streamPos += skipped;
            }
        } else {
            ctx->streamPos = Offset;
        }
    }

    ULONG totalRead = 0;
    uint8_t* dst = (uint8_t*)Buffer;
    while (totalRead < maxWant) {
        ULONG chunk = 0;
        HRESULT hr = ctx->readStream->Read(dst + totalRead, maxWant - totalRead, &chunk);
        if (FAILED(hr)) {
            if (totalRead > 0) break;
            return STATUS_UNSUCCESSFUL;
        }
        if (chunk == 0) break;
        totalRead += chunk;
        ctx->streamPos += chunk;
    }
    *PBytesTransferred = totalRead;
    return (totalRead > 0) ? STATUS_SUCCESS : STATUS_END_OF_FILE;
}

static NTSTATUS WriteOp(FSP_FILE_SYSTEM* FileSystem,
                        PVOID FileContext, PVOID Buffer, UINT64 Offset, ULONG Length,
                        BOOLEAN WriteToEndOfFile, BOOLEAN ConstrainedIo,
                        PULONG PBytesTransferred, FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    *PBytesTransferred = 0;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx || ctx->isDir) return STATUS_INVALID_PARAMETER;

    if (ctx->hTempWrite == INVALID_HANDLE_VALUE) {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempDir);
        wchar_t tempFile[MAX_PATH]{};
        swprintf(tempFile, MAX_PATH, L"%lsmtp_drive_%lu_%llu.tmp",
                 tempDir, (unsigned long)GetCurrentProcessId(),
                 (unsigned long long)g_tempCounter.fetch_add(1));
        ctx->hTempWrite = CreateFileW(tempFile, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (ctx->hTempWrite == INVALID_HANDLE_VALUE) return STATUS_INSUFFICIENT_RESOURCES;
        ctx->tempWritePath = tempFile;
        ctx->isWrite = true;
        ctx->dirtyWrite = true;
    }

    if (ConstrainedIo && Offset >= ctx->size) {
        fillCtxFileInfo(ctx, FileInfo);
        return STATUS_SUCCESS;
    }

    LARGE_INTEGER li{};
    li.QuadPart = WriteToEndOfFile ? (LONGLONG)ctx->size : (LONGLONG)Offset;
    if (!SetFilePointerEx(ctx->hTempWrite, li, nullptr, FILE_BEGIN)) return STATUS_UNSUCCESSFUL;

    ULONG toWrite = Length;
    if (ConstrainedIo && (uint64_t)li.QuadPart + toWrite > ctx->size) {
        toWrite = (ULONG)(ctx->size - (uint64_t)li.QuadPart);
    }

    DWORD written = 0;
    if (!WriteFile(ctx->hTempWrite, Buffer, toWrite, &written, nullptr)) return STATUS_UNSUCCESSFUL;
    *PBytesTransferred = written;
    uint64_t endPos = (uint64_t)li.QuadPart + written;
    if (endPos > ctx->size) ctx->size = endPos;
    ctx->writeTime = WpdBackend::nowFileTime();
    ctx->dirtyWrite = true;
    fillCtxFileInfo(ctx, FileInfo);
    return STATUS_SUCCESS;
}

static NTSTATUS FlushOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext, FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (ctx) {
        if (ctx->hTempWrite != INVALID_HANDLE_VALUE) FlushFileBuffers(ctx->hTempWrite);
        fillCtxFileInfo(ctx, FileInfo);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS GetFileInfoOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext, FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx) return STATUS_INVALID_PARAMETER;
    fillCtxFileInfo(ctx, FileInfo);
    return STATUS_SUCCESS;
}

static NTSTATUS SetBasicInfoOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext, UINT32 FileAttributes,
                               UINT64 CreationTime, UINT64 LastAccessTime, UINT64 LastWriteTime, UINT64 ChangeTime,
                               FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    (void)FileAttributes;
    (void)CreationTime;
    (void)LastAccessTime;
    (void)ChangeTime;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx) return STATUS_INVALID_PARAMETER;
    if (LastWriteTime) ctx->writeTime = LastWriteTime;
    fillCtxFileInfo(ctx, FileInfo);
    return STATUS_SUCCESS;
}

static NTSTATUS SetFileSizeOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext,
                              UINT64 NewSize, BOOLEAN SetAllocationSize, FSP_FSCTL_FILE_INFO* FileInfo) {
    (void)FileSystem;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx || ctx->isDir) return STATUS_INVALID_PARAMETER;
    if (!SetAllocationSize) {
        if (ctx->hTempWrite != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER li{};
            li.QuadPart = (LONGLONG)NewSize;
            SetFilePointerEx(ctx->hTempWrite, li, nullptr, FILE_BEGIN);
            SetEndOfFile(ctx->hTempWrite);
            ctx->dirtyWrite = true;
        }
        ctx->size = NewSize;
    }
    fillCtxFileInfo(ctx, FileInfo);
    return STATUS_SUCCESS;
}

static NTSTATUS CanDeleteOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext, PWSTR FileName) {
    (void)FileSystem;
    (void)FileContext;
    ensureThreadCom();
    std::wstring norm = normalizeWinPath(FileName);
    if (norm == L"\\") return STATUS_ACCESS_DENIED;

    if (activeBackendIsAdb()) {
        MtpNode node;
        if (!g_adb.resolvePath(norm, node)) return STATUS_OBJECT_NAME_NOT_FOUND;
        if (node.isDir) {
            std::vector<adb::DirEntry> entries;
            if (g_adb.listDirCached(norm, entries) && !entries.empty()) {
                return STATUS_DIRECTORY_NOT_EMPTY;
            }
        }
        return STATUS_SUCCESS;
    }

    std::lock_guard<std::mutex> lock(g_wpd.mtx);
    MtpNode node;
    if (!g_wpd.resolvePathLocked(norm, node)) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (node.isDir) {
        g_wpd.loadChildrenLocked(toLowerW(norm), true);
        auto it = g_wpd.nodes.find(toLowerW(norm));
        if (it != g_wpd.nodes.end() && !it->second.childKeys.empty()) {
            return STATUS_DIRECTORY_NOT_EMPTY;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS RenameOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext,
                         PWSTR FileName, PWSTR NewFileName, BOOLEAN ReplaceIfExists) {
    (void)FileSystem;
    (void)FileContext;
    (void)ReplaceIfExists;
    ensureThreadCom();

    std::wstring srcNorm = normalizeWinPath(FileName);
    std::wstring dstNorm = normalizeWinPath(NewFileName);
    if (srcNorm == L"\\" || dstNorm == L"\\") return STATUS_ACCESS_DENIED;

    if (activeBackendIsAdb()) {
        std::string cmd = "mv " + adb::shQuote(adb::winNormToSdcardUtf8(srcNorm)) + " " +
                          adb::shQuote(adb::winNormToSdcardUtf8(dstNorm));
        std::string out;
        if (!adb::runExecCommand(cmd, out)) return STATUS_ACCESS_DENIED;
        g_adb.invalidateDir(parentOf(srcNorm));
        g_adb.invalidateDir(parentOf(dstNorm));
        return STATUS_SUCCESS;
    }

    std::lock_guard<std::mutex> lock(g_wpd.mtx);
    MtpNode srcNode;
    if (!g_wpd.resolvePathLocked(srcNorm, srcNode)) return STATUS_OBJECT_NAME_NOT_FOUND;

    std::wstring srcParent = parentOf(srcNorm);
    std::wstring dstParent = parentOf(dstNorm);
    std::wstring newBase = baseNameOf(dstNorm);

    if (toLowerW(srcParent) != toLowerW(dstParent)) {
        MtpNode dstParentNode;
        if (!g_wpd.resolvePathLocked(dstParent, dstParentNode) || !dstParentNode.isDir) {
            return STATUS_OBJECT_PATH_NOT_FOUND;
        }
        IPortableDevicePropVariantCollection* arr = nullptr;
        CoCreateInstance(CLSID_PortableDevicePropVariantCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&arr));
        if (!arr) return STATUS_INSUFFICIENT_RESOURCES;
        PROPVARIANT pv{};
        pv.vt = VT_LPWSTR;
        pv.pwszVal = (LPWSTR)srcNode.objId.c_str();
        arr->Add(&pv);
        IPortableDevicePropVariantCollection* res = nullptr;
        HRESULT hr = g_wpd.content->Move(arr, dstParentNode.objId.c_str(), &res);
        if (res) res->Release();
        arr->Release();
        if (FAILED(hr)) return STATUS_ACCESS_DENIED;
    }

    if (baseNameOf(srcNorm) != newBase) {
        IPortableDeviceValues* vals = nullptr;
        CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&vals));
        if (vals) {
            vals->SetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, newBase.c_str());
            vals->SetStringValue(WPD_OBJECT_NAME, newBase.c_str());
            IPortableDeviceValues* outVals = nullptr;
            g_wpd.props->SetValues(srcNode.objId.c_str(), vals, &outVals);
            if (outVals) outVals->Release();
            vals->Release();
        }
    }

    g_wpd.invalidateDirLocked(srcParent);
    g_wpd.invalidateDirLocked(dstParent);
    return STATUS_SUCCESS;
}

static VOID CleanupOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext, PWSTR FileName, ULONG Flags) {
    (void)FileSystem;
    ensureThreadCom();
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx) return;

    if (Flags & FspCleanupDelete) {
        std::wstring norm = FileName ? normalizeWinPath(FileName) : ctx->normPath;
        if (ctx->useAdb || activeBackendIsAdb()) {
            std::string cmd = "rm -rf " + adb::shQuote(adb::winNormToSdcardUtf8(norm));
            std::string out;
            adb::runExecCommand(cmd, out);
            g_adb.invalidateDir(parentOf(norm));
        } else {
            std::lock_guard<std::mutex> lock(g_wpd.mtx);
            MtpNode node;
            if (g_wpd.resolvePathLocked(norm, node)) {
                IPortableDevicePropVariantCollection* arr = nullptr;
                CoCreateInstance(CLSID_PortableDevicePropVariantCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&arr));
                if (arr) {
                    PROPVARIANT pv{};
                    pv.vt = VT_LPWSTR;
                    pv.pwszVal = (LPWSTR)node.objId.c_str();
                    arr->Add(&pv);
                    IPortableDevicePropVariantCollection* res = nullptr;
                    DWORD delFlags = node.isDir ? PORTABLE_DEVICE_DELETE_WITH_RECURSION : PORTABLE_DEVICE_DELETE_NO_RECURSION;
                    g_wpd.content->Delete(delFlags, arr, &res);
                    if (res) res->Release();
                    arr->Release();
                    g_wpd.invalidateDirLocked(parentOf(norm));
                }
            }
        }
        if (ctx->hTempWrite != INVALID_HANDLE_VALUE) {
            CloseHandle(ctx->hTempWrite);
            ctx->hTempWrite = INVALID_HANDLE_VALUE;
        }
        if (!ctx->tempWritePath.empty()) DeleteFileW(ctx->tempWritePath.c_str());
        ctx->dirtyWrite = false;
        return;
    }

    if (ctx->dirtyWrite && ctx->hTempWrite != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(ctx->hTempWrite);
        LARGE_INTEGER fsz{};
        GetFileSizeEx(ctx->hTempWrite, &fsz);
        CloseHandle(ctx->hTempWrite);
        ctx->hTempWrite = INVALID_HANDLE_VALUE;

        std::wstring pPath = parentOf(ctx->normPath);
        std::wstring base = baseNameOf(ctx->normPath);

        if (ctx->useAdb || activeBackendIsAdb()) {
            adb::sendFile(ctx->tempWritePath, adb::winNormToSdcardUtf8(ctx->normPath));
            g_adb.invalidateDir(pPath);
        } else {
            std::lock_guard<std::mutex> lock(g_wpd.mtx);
            if (g_wpd.ensureConnectedLocked()) {
                MtpNode parentNode;
                if (g_wpd.resolvePathLocked(pPath, parentNode) && parentNode.isDir) {
                    MtpNode oldNode;
                    if (g_wpd.resolvePathLocked(ctx->normPath, oldNode) && !oldNode.isDir) {
                        IPortableDevicePropVariantCollection* arr = nullptr;
                        CoCreateInstance(CLSID_PortableDevicePropVariantCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&arr));
                        if (arr) {
                            PROPVARIANT pv{};
                            pv.vt = VT_LPWSTR;
                            pv.pwszVal = (LPWSTR)oldNode.objId.c_str();
                            arr->Add(&pv);
                            IPortableDevicePropVariantCollection* res = nullptr;
                            g_wpd.content->Delete(PORTABLE_DEVICE_DELETE_NO_RECURSION, arr, &res);
                            if (res) res->Release();
                            arr->Release();
                        }
                    }

                    IPortableDeviceValues* vals = nullptr;
                    CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&vals));
                    if (vals) {
                        vals->SetStringValue(WPD_OBJECT_PARENT_ID, parentNode.objId.c_str());
                        vals->SetStringValue(WPD_OBJECT_NAME, base.c_str());
                        vals->SetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, base.c_str());
                        vals->SetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, (ULONGLONG)fsz.QuadPart);
                        vals->SetGuidValue(WPD_OBJECT_CONTENT_TYPE, WPD_CONTENT_TYPE_GENERIC_FILE);

                        IStream* dstStream = nullptr;
                        DWORD optBuf = 0;
                        HRESULT hr = g_wpd.content->CreateObjectWithPropertiesAndData(vals, &dstStream, &optBuf, nullptr);
                        vals->Release();

                        if (SUCCEEDED(hr) && dstStream) {
                            HANDLE hSrc = CreateFileW(ctx->tempWritePath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                                      nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
                            if (hSrc != INVALID_HANDLE_VALUE) {
                                DWORD bufSz = std::max<DWORD>(optBuf ? optBuf : 262144, 262144);
                                std::vector<uint8_t> buf(bufSz);
                                DWORD br = 0;
                                while (ReadFile(hSrc, buf.data(), bufSz, &br, nullptr) && br > 0) {
                                    ULONG bw = 0;
                                    if (FAILED(dstStream->Write(buf.data(), br, &bw))) break;
                                }
                                CloseHandle(hSrc);
                            }
                            dstStream->Commit(STGC_DEFAULT);
                            dstStream->Release();
                            g_wpd.invalidateDirLocked(pPath);
                        }
                    }
                }
            }
        }
        DeleteFileW(ctx->tempWritePath.c_str());
        ctx->dirtyWrite = false;
    }
}

static VOID CloseOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext) {
    (void)FileSystem;
    ensureThreadCom();
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx) return;
    if (ctx->adbRecv) {
        ctx->adbRecv->close();
        ctx->adbRecv.reset();
    }
    if (ctx->readStream) {
        std::lock_guard<std::mutex> lock(g_wpd.mtx);
        if (g_activeReadCtx == ctx) g_activeReadCtx = nullptr;
        ctx->readStream->Release();
        ctx->readStream = nullptr;
    }
    if (ctx->hTempWrite != INVALID_HANDLE_VALUE) {
        CloseHandle(ctx->hTempWrite);
        ctx->hTempWrite = INVALID_HANDLE_VALUE;
    }
    if (!ctx->tempWritePath.empty()) {
        DeleteFileW(ctx->tempWritePath.c_str());
    }
    delete ctx;
}

static NTSTATUS ReadDirectoryOp(FSP_FILE_SYSTEM* FileSystem,
                                PVOID FileContext, PWSTR Pattern, PWSTR Marker,
                                PVOID Buffer, ULONG Length, PULONG PBytesTransferred) {
    (void)FileSystem;
    (void)Pattern;
    ensureThreadCom();
    *PBytesTransferred = 0;
    auto* ctx = (MtpFileCtx*)FileContext;
    if (!ctx || !ctx->isDir) return STATUS_NOT_A_DIRECTORY;

    std::vector<MtpNode> entries;

    if (ctx->useAdb || activeBackendIsAdb()) {
        std::vector<adb::DirEntry> adbEntries;
        if (!g_adb.listDirCached(ctx->normPath, adbEntries)) {
            return STATUS_UNSUCCESSFUL;
        }
        entries.reserve(adbEntries.size() + 2);
        if (ctx->normPath != L"\\") {
            MtpNode dot; dot.name = L"."; dot.isDir = true; dot.writeTime = ctx->writeTime; dot.indexNumber = ctx->indexNumber;
            MtpNode dotdot; dotdot.name = L".."; dotdot.isDir = true; dotdot.writeTime = ctx->writeTime; dotdot.indexNumber = 1;
            entries.push_back(dot);
            entries.push_back(dotdot);
        }
        for (const auto& ae : adbEntries) {
            MtpNode n;
            n.name = ae.name;
            n.isDir = ae.isDir;
            n.size = ae.size;
            n.writeTime = ae.writeTime;
            n.indexNumber = ae.ino;
            entries.push_back(std::move(n));
        }
    } else {
        std::lock_guard<std::mutex> lock(g_wpd.mtx);
        std::wstring dirKey = toLowerW(ctx->normPath);
        if (!g_wpd.loadChildrenLocked(dirKey, false)) {
            return STATUS_UNSUCCESSFUL;
        }

        auto dit = g_wpd.nodes.find(dirKey);
        if (dit == g_wpd.nodes.end()) return STATUS_OBJECT_NAME_NOT_FOUND;

        entries.reserve(dit->second.childKeys.size() + 2);
        if (ctx->normPath != L"\\") {
            MtpNode dot = dit->second;
            dot.name = L".";
            entries.push_back(dot);

            MtpNode dotdot = dit->second;
            dotdot.name = L"..";
            auto pit = g_wpd.nodes.find(toLowerW(parentOf(ctx->normPath)));
            if (pit != g_wpd.nodes.end()) {
                dotdot.indexNumber = pit->second.indexNumber;
                dotdot.writeTime = pit->second.writeTime;
            }
            entries.push_back(dotdot);
        }

        for (const auto& ck : dit->second.childKeys) {
            auto cit = g_wpd.nodes.find(ck);
            if (cit != g_wpd.nodes.end()) {
                entries.push_back(cit->second);
            }
        }
    }

    std::sort(entries.begin(), entries.end(), [](const MtpNode& a, const MtpNode& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });

    uint8_t dirInfoBuf[sizeof(FSP_FSCTL_DIR_INFO) + MAX_PATH * sizeof(wchar_t)]{};
    auto* di = (FSP_FSCTL_DIR_INFO*)dirInfoBuf;

    bool pastMarker = (Marker == nullptr);
    bool addedAll = true;
    for (const auto& entry : entries) {
        if (!pastMarker) {
            if (_wcsicmp(entry.name.c_str(), Marker) == 0) {
                pastMarker = true;
            }
            continue;
        }
        size_t nameLen = entry.name.size();
        if (nameLen >= MAX_PATH) continue;
        std::memset(di, 0, sizeof(FSP_FSCTL_DIR_INFO));
        di->Size = (UINT16)(sizeof(FSP_FSCTL_DIR_INFO) + nameLen * sizeof(wchar_t));
        fillFileInfo(entry, &di->FileInfo);
        memcpy(di->FileNameBuf, entry.name.c_str(), nameLen * sizeof(wchar_t));
        if (!pFspFileSystemAddDirInfo(di, Buffer, Length, PBytesTransferred)) {
            addedAll = false;
            break;
        }
    }
    if (addedAll) {
        pFspFileSystemAddDirInfo(nullptr, Buffer, Length, PBytesTransferred);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS GetSecurityOp(FSP_FILE_SYSTEM* FileSystem, PVOID FileContext,
                              PSECURITY_DESCRIPTOR SecurityDescriptor, SIZE_T* PSecurityDescriptorSize) {
    (void)FileSystem;
    (void)FileContext;
    if (PSecurityDescriptorSize) {
        if (!SecurityDescriptor) {
            *PSecurityDescriptorSize = g_worldSDSize;
            return STATUS_SUCCESS;
        }
        if (*PSecurityDescriptorSize < g_worldSDSize) {
            *PSecurityDescriptorSize = g_worldSDSize;
            return STATUS_BUFFER_OVERFLOW;
        }
        *PSecurityDescriptorSize = g_worldSDSize;
        if (g_worldSD) {
            memcpy(SecurityDescriptor, g_worldSD, g_worldSDSize);
        }
    }
    return STATUS_SUCCESS;
}

// ---------------- Catchcopy Pipe Client & Explorer MTP Paste Hook ----------------

static const GUID kCLSID_ShellWindows = {0x9ba05972,0xf6a8,0x11cf,{0xa4,0x42,0x00,0xa0,0xc9,0x0a,0x8f,0x39}};
static const IID  kIID_IShellWindows  = {0x85cb6900,0x4d95,0x11cf,{0x96,0x0c,0x00,0x80,0xc7,0xf4,0xee,0x85}};

static std::string buildCatchcopyPipeName() {
    char uname[256]{};
    DWORD len = 255;
    if (!GetUserNameA(uname, &len)) return "";
    std::string pipe = "\\\\.\\pipe\\advanced-copier-";
    char hex[8];
    for (size_t i = 0; uname[i]; ++i) {
        snprintf(hex, sizeof(hex), "%.2x00", (unsigned char)uname[i]);
        pipe += hex;
    }
    return pipe;
}

static void appendBE32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back((uint8_t)((v >> 24) & 0xFF));
    buf.push_back((uint8_t)((v >> 16) & 0xFF));
    buf.push_back((uint8_t)((v >> 8) & 0xFF));
    buf.push_back((uint8_t)(v & 0xFF));
}

static void appendBEWStr(std::vector<uint8_t>& buf, const std::wstring& s) {
    uint32_t byteLen = (uint32_t)(s.size() * 2);
    appendBE32(buf, byteLen);
    for (wchar_t ch : s) {
        uint16_t u = (uint16_t)ch;
        buf.push_back((uint8_t)((u >> 8) & 0xFF));
        buf.push_back((uint8_t)(u & 0xFF));
    }
}

static bool sendCatchcopyOrder(HANDLE hPipe, uint32_t orderId, const std::vector<std::wstring>& args) {
    uint32_t payloadSize = 12;
    for (const auto& a : args) {
        if (!a.empty()) {
            payloadSize += 4 + (uint32_t)(a.size() * 2);
        }
    }
    std::vector<uint8_t> pkt;
    pkt.reserve(payloadSize);
    appendBE32(pkt, payloadSize);
    appendBE32(pkt, orderId);
    appendBE32(pkt, (uint32_t)args.size());
    for (const auto& a : args) {
        if (!a.empty()) appendBEWStr(pkt, a);
    }
    DWORD written = 0;
    return WriteFile(hPipe, pkt.data(), (DWORD)pkt.size(), &written, nullptr) && written == pkt.size();
}

static bool readCatchcopyAck(HANDLE hPipe) {
    DWORD lenBE = 0;
    DWORD br = 0;
    if (!ReadFile(hPipe, &lenBE, 4, &br, nullptr) || br != 4) return false;
    uint32_t total = ((lenBE & 0xFF) << 24) | ((lenBE & 0xFF00) << 8) |
                     ((lenBE & 0xFF0000) >> 8) | ((lenBE >> 24) & 0xFF);
    if (total <= 4 || total > 65536) return false;
    std::vector<uint8_t> rest(total - 4);
    DWORD got = 0;
    while (got < rest.size()) {
        DWORD chunk = 0;
        if (!ReadFile(hPipe, rest.data() + got, (DWORD)(rest.size() - got), &chunk, nullptr) || chunk == 0) break;
        got += chunk;
    }
    return got == rest.size();
}

static bool sendTransferToUltracopier(const std::vector<std::wstring>& sources, const std::wstring& dest, bool isMove) {
    if (sources.empty() || dest.empty()) return false;
    std::string pipeName = buildCatchcopyPipeName();
    if (pipeName.empty()) return false;

    HANDLE hPipe = CreateFileA(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hPipe == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeA(pipeName.c_str(), 3000)) {
            hPipe = CreateFileA(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        }
    }
    if (hPipe == INVALID_HANDLE_VALUE) return false;

    uint32_t orderId = 0;
    bool ok = sendCatchcopyOrder(hPipe, orderId++, {L"protocol", L"0002"}) && readCatchcopyAck(hPipe);
    if (ok) ok = sendCatchcopyOrder(hPipe, orderId++, {L"client", L"Windows Explorer MTP Bridge"}) && readCatchcopyAck(hPipe);
    if (ok) {
        std::vector<std::wstring> cmd;
        cmd.push_back(isMove ? L"mv" : L"cp");
        for (const auto& s : sources) cmd.push_back(s);
        cmd.push_back(dest);
        ok = sendCatchcopyOrder(hPipe, orderId++, cmd);
        FlushFileBuffers(hPipe);
        Sleep(250);
    }
    CloseHandle(hPipe);
    return ok;
}

static bool getExplorerActiveFolder(HWND fg, std::wstring& outPath, bool& outIsMtp) {
    outPath.clear();
    outIsMtp = false;
    if (!fg) return false;

    wchar_t cls[64]{};
    GetClassNameW(fg, cls, 64);
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) {
        wchar_t p[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, p))) {
            outPath = p;
            return true;
        }
        return false;
    }
    if (wcscmp(cls, L"CabinetWClass") != 0 && wcscmp(cls, L"ExploreWClass") != 0) {
        return false;
    }

    HWND activeTab = FindWindowExW(fg, nullptr, L"ShellTabWindowClass", nullptr);
    IShellWindows* psw = nullptr;
    if (FAILED(CoCreateInstance(kCLSID_ShellWindows, nullptr, CLSCTX_ALL, kIID_IShellWindows, (void**)&psw)) || !psw) {
        return false;
    }

    long n = 0;
    psw->get_Count(&n);
    std::wstring firstPath;
    bool firstIsMtp = false;

    for (long i = 0; i < n && outPath.empty(); ++i) {
        VARIANT v{};
        v.vt = VT_I4;
        v.lVal = i;
        IDispatch* pd = nullptr;
        if (SUCCEEDED(psw->Item(v, &pd)) && pd) {
            IWebBrowserApp* wb = nullptr;
            if (SUCCEEDED(pd->QueryInterface(IID_IWebBrowserApp, (void**)&wb)) && wb) {
                SHANDLE_PTR hw = 0;
                wb->get_HWND(&hw);
                if ((HWND)hw == fg) {
                    IServiceProvider* sp = nullptr;
                    if (SUCCEEDED(wb->QueryInterface(IID_IServiceProvider, (void**)&sp)) && sp) {
                        IShellBrowser* sb = nullptr;
                        if (SUCCEEDED(sp->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, (void**)&sb)) && sb) {
                            HWND tab = nullptr;
                            bool isActiveTab = (activeTab == nullptr || (SUCCEEDED(sb->GetWindow(&tab)) && tab == activeTab));
                            IShellView* sv = nullptr;
                            if (SUCCEEDED(sb->QueryActiveShellView(&sv)) && sv) {
                                IFolderView* fv = nullptr;
                                if (SUCCEEDED(sv->QueryInterface(IID_IFolderView, (void**)&fv)) && fv) {
                                    IPersistFolder2* pf = nullptr;
                                    if (SUCCEEDED(fv->GetFolder(IID_IPersistFolder2, (void**)&pf)) && pf) {
                                        LPITEMIDLIST pidl = nullptr;
                                        if (SUCCEEDED(pf->GetCurFolder(&pidl)) && pidl) {
                                            wchar_t fsBuf[MAX_PATH]{};
                                            if (SHGetPathFromIDListW(pidl, fsBuf) && fsBuf[0]) {
                                                if (isActiveTab) {
                                                    outPath = fsBuf;
                                                    outIsMtp = false;
                                                } else if (firstPath.empty()) {
                                                    firstPath = fsBuf;
                                                    firstIsMtp = false;
                                                }
                                            } else {
                                                std::wstring mapped;
                                                if (tryMapPidlToPath(pidl, mapped, g_driveLetter)) {
                                                    if (isActiveTab) {
                                                        outPath = mapped;
                                                        outIsMtp = true;
                                                    } else if (firstPath.empty()) {
                                                        firstPath = mapped;
                                                        firstIsMtp = true;
                                                    }
                                                }
                                            }
                                            CoTaskMemFree(pidl);
                                        }
                                        pf->Release();
                                    }
                                    fv->Release();
                                }
                                sv->Release();
                            }
                            sb->Release();
                        }
                        sp->Release();
                    }
                }
                wb->Release();
            }
            pd->Release();
        }
    }
    psw->Release();

    if (outPath.empty() && !firstPath.empty()) {
        outPath = firstPath;
        outIsMtp = firstIsMtp;
    }
    return !outPath.empty();
}

static bool pasteContextIsShellFolder() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    wchar_t cls[64]{};
    GetClassNameW(fg, cls, 64);
    bool isExplorer = (wcscmp(cls, L"CabinetWClass") == 0 || wcscmp(cls, L"ExploreWClass") == 0);
    bool isDesktop = (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0);
    if (!isExplorer && !isDesktop) return false;

    GUITHREADINFO gti{};
    gti.cbSize = sizeof(gti);
    if (GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gti) && gti.hwndFocus) {
        wchar_t fcls[64]{};
        GetClassNameW(gti.hwndFocus, fcls, 64);
        if (wcscmp(fcls, L"Edit") == 0 || wcscmp(fcls, L"ComboBox") == 0 ||
            wcscmp(fcls, L"ComboBoxEx32") == 0 || wcscmp(fcls, L"RichEdit20W") == 0 ||
            wcscmp(fcls, L"RICHEDIT50W") == 0) {
            return false;
        }
    }
    return true;
}

static const UINT WM_APP_DO_MTP_PASTE = WM_APP + 1;
static HWND g_hookHwnd = nullptr;
static HHOOK g_kbHook = nullptr;
static std::mutex g_hookStateMtx;
static std::atomic<bool> g_clipHasMtp{false};
static std::vector<std::wstring> g_clipMtpSources;
static bool g_clipMtpIsMove = false;
static std::atomic<bool> g_activeTabIsMtp{false};
static std::wstring g_activeTabMtpPath;
static std::atomic<bool> g_sc2Active{false};

static void refreshClipboardMtpState() {
    if (IsClipboardFormatAvailable(CF_HDROP)) {
        std::lock_guard<std::mutex> lk(g_hookStateMtx);
        g_clipMtpSources.clear();
        g_clipHasMtp = false;
        return;
    }
    IDataObject* pDO = nullptr;
    if (FAILED(OleGetClipboard(&pDO)) || !pDO) {
        std::lock_guard<std::mutex> lk(g_hookStateMtx);
        g_clipMtpSources.clear();
        g_clipHasMtp = false;
        return;
    }
    std::vector<std::wstring> paths;
    bool usedMtp = false;
    bool ok = extractSourcesFromDataObject(pDO, paths, usedMtp, g_driveLetter);

    bool isMove = false;
    static UINT cfPDE = RegisterClipboardFormatW(L"Preferred DropEffect");
    FORMATETC fmtPDE = { (CLIPFORMAT)cfPDE, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM stgPDE{};
    if (SUCCEEDED(pDO->GetData(&fmtPDE, &stgPDE))) {
        DWORD* pe = (DWORD*)GlobalLock(stgPDE.hGlobal);
        if (pe) {
            isMove = (((*pe) & DROPEFFECT_MOVE) != 0);
            GlobalUnlock(stgPDE.hGlobal);
        }
        ReleaseStgMedium(&stgPDE);
    }
    pDO->Release();

    std::lock_guard<std::mutex> lk(g_hookStateMtx);
    if (ok && usedMtp && !paths.empty()) {
        g_clipMtpSources = std::move(paths);
        g_clipMtpIsMove = isMove;
        g_clipHasMtp = true;
    } else {
        g_clipMtpSources.clear();
        g_clipMtpIsMove = false;
        g_clipHasMtp = false;
    }
}

static void refreshActiveTabState() {
    static int s_sc2Tick = 0;
    if ((s_sc2Tick++ % 5) == 0) {
        bool active = false;
        if (sc2::isMutexPresent()) {
            sc2::Client sc;
            if (sc.connect() && sc.isAlive() && sc.isEnabled()) {
                active = true;
            }
        }
        g_sc2Active = active;
    }
    HWND fg = GetForegroundWindow();
    std::wstring path;
    bool isMtp = false;
    if (getExplorerActiveFolder(fg, path, isMtp) && isMtp) {
        std::lock_guard<std::mutex> lk(g_hookStateMtx);
        g_activeTabMtpPath = path;
        g_activeTabIsMtp = true;
    } else {
        std::lock_guard<std::mutex> lk(g_hookStateMtx);
        g_activeTabMtpPath.clear();
        g_activeTabIsMtp = false;
    }
}

static void executeMtpPaste() {
    HWND fg = GetForegroundWindow();
    std::wstring dest;
    bool destIsMtp = false;
    if (!getExplorerActiveFolder(fg, dest, destIsMtp) || dest.empty()) {
        return;
    }

    std::vector<std::wstring> sources;
    bool isMove = false;

    if (g_clipHasMtp.load()) {
        std::lock_guard<std::mutex> lk(g_hookStateMtx);
        sources = g_clipMtpSources;
        isMove = g_clipMtpIsMove;
    } else {
        IDataObject* pDO = nullptr;
        if (SUCCEEDED(OleGetClipboard(&pDO)) && pDO) {
            bool usedMtp = false;
            extractSourcesFromDataObject(pDO, sources, usedMtp, g_driveLetter);
            static UINT cfPDE = RegisterClipboardFormatW(L"Preferred DropEffect");
            FORMATETC fmtPDE = { (CLIPFORMAT)cfPDE, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM stgPDE{};
            if (SUCCEEDED(pDO->GetData(&fmtPDE, &stgPDE))) {
                DWORD* pe = (DWORD*)GlobalLock(stgPDE.hGlobal);
                if (pe) {
                    isMove = (((*pe) & DROPEFFECT_MOVE) != 0);
                    GlobalUnlock(stgPDE.hGlobal);
                }
                ReleaseStgMedium(&stgPDE);
            }
            pDO->Release();
        }
    }

    if (!sources.empty()) {
        if (!sc2::sendTransfer(sources, dest, isMove)) {
            sendTransferToUltracopier(sources, dest, isMove);
        }
    }
}

static LRESULT CALLBACK mtpPasteKeyboardProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* k = (const KBDLLHOOKSTRUCT*)lParam;
        if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) && k->vkCode == 'V') {
            if (pasteContextIsShellFolder()) {
                bool clipMtp = g_clipHasMtp.load();
                bool clipDrop = IsClipboardFormatAvailable(CF_HDROP);
                bool destMtp = clipDrop && g_activeTabIsMtp.load();
                bool sc2All = clipDrop && g_sc2Active.load();
                if ((clipMtp || destMtp || sc2All) && g_hookHwnd) {
                    PostMessageW(g_hookHwnd, WM_APP_DO_MTP_PASTE, 0, 0);
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(g_kbHook, code, wParam, lParam);
}

static LRESULT CALLBACK hookWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CLIPBOARDUPDATE:
            refreshClipboardMtpState();
            return 0;
        case WM_TIMER:
            if (wParam == 1) refreshActiveTabState();
            return 0;
        case WM_APP_DO_MTP_PASTE:
            executeMtpPaste();
            return 0;
        case WM_DESTROY:
            RemoveClipboardFormatListener(hwnd);
            KillTimer(hwnd, 1);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

static void pasteHookThreadMain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    WNDCLASSW wc{};
    wc.lpfnWndProc = hookWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MtpPasteHookMsgWnd";
    RegisterClassW(&wc);

    g_hookHwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (g_hookHwnd) {
        AddClipboardFormatListener(g_hookHwnd);
        SetTimer(g_hookHwnd, 1, 180, nullptr);
        refreshClipboardMtpState();
        refreshActiveTabState();
    }

    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, mtpPasteKeyboardProc, GetModuleHandleW(nullptr), 0);

    MSG msg;
    while (g_running && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_kbHook) {
        UnhookWindowsHookEx(g_kbHook);
        g_kbHook = nullptr;
    }
    if (g_hookHwnd) {
        DestroyWindow(g_hookHwnd);
        g_hookHwnd = nullptr;
    }
    CoUninitialize();
}

static BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
    (void)ctrlType;
    g_running = false;
    if (g_hookHwnd) PostMessageW(g_hookHwnd, WM_CLOSE, 0, 0);
    if (g_fs) {
        pFspFileSystemRemoveMountPoint(g_fs);
        pFspFileSystemStopDispatcher(g_fs);
    }
    return TRUE;
}

static int runMain(int argc, wchar_t** argv) {
    std::wstring mountPoint = L"M:";
    bool enablePasteHook = true;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--mount") == 0 && i + 1 < argc) {
            mountPoint = argv[++i];
            if (!mountPoint.empty()) g_driveLetter = (wchar_t)towupper(mountPoint[0]);
        } else if (wcscmp(argv[i], L"--no-paste-hook") == 0) {
            enablePasteHook = false;
        } else if (wcscmp(argv[i], L"--background") == 0) {
            HWND cw = GetConsoleWindow();
            if (cw) ShowWindow(cw, SW_HIDE);
        } else if (wcscmp(argv[i], L"--test-wpd") == 0) {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (adb::isDeviceConnected()) {
                std::vector<adb::DirEntry> entries;
                adb::listDirectory("/sdcard", entries);
                std::wprintf(L"[MTPDrive] ADB mode active, /sdcard entries=%zu\n", entries.size());
                return 0;
            }
            std::lock_guard<std::mutex> lock(g_wpd.mtx);
            if (!g_wpd.ensureConnectedLocked()) {
                std::fwprintf(stderr, L"[MTPDrive] No MTP or ADB device found.\n");
                return 1;
            }
            return 0;
        }
    }

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;;FA;;;WD)", SDDL_REVISION_1, &g_worldSD, &g_worldSDSize)) {
        std::fwprintf(stderr, L"[MTPDrive] Failed to create security descriptor.\n");
        return 1;
    }

    if (!loadWinFsp()) {
        return 1;
    }

    if (activeBackendIsAdb()) {
        std::wprintf(L"[MTPDrive] Using fast ADB Sync backend (/sdcard)\n");
    } else {
        std::lock_guard<std::mutex> lock(g_wpd.mtx);
        g_wpd.ensureConnectedLocked();
    }

    FSP_FSCTL_VOLUME_PARAMS vp{};
    vp.Version = sizeof(vp);
    vp.SectorSize = 4096;
    vp.SectorsPerAllocationUnit = 1;
    vp.MaxComponentLength = 255;
    vp.FileInfoTimeout = 1000;
    vp.VolumeInfoTimeoutValid = 1;
    vp.VolumeInfoTimeout = 5000;
    vp.DirInfoTimeoutValid = 1;
    vp.DirInfoTimeout = 2000;
    vp.CaseSensitiveSearch = 0;
    vp.CasePreservedNames = 1;
    vp.UnicodeOnDisk = 1;
    vp.PersistentAcls = 0;
    vp.PostCleanupWhenModifiedOnly = 1;
    vp.AlwaysUseDoubleBuffering = 1;
    vp.UmFileContextIsUserContext2 = 1;
    vp.VolumeSerialNumber = 0x50495041;
    wcscpy(vp.FileSystemName, L"NTFS");

    FSP_FILE_SYSTEM_INTERFACE iface{};
    iface.GetVolumeInfo = GetVolumeInfoOp;
    iface.GetSecurityByName = GetSecurityByNameOp;
    iface.Create = CreateOp;
    iface.Open = OpenOp;
    iface.Overwrite = OverwriteOp;
    iface.Cleanup = CleanupOp;
    iface.Close = CloseOp;
    iface.Read = ReadOp;
    iface.Write = WriteOp;
    iface.Flush = FlushOp;
    iface.GetFileInfo = GetFileInfoOp;
    iface.SetBasicInfo = SetBasicInfoOp;
    iface.SetFileSize = SetFileSizeOp;
    iface.CanDelete = CanDeleteOp;
    iface.Rename = RenameOp;
    iface.GetSecurity = GetSecurityOp;
    iface.ReadDirectory = ReadDirectoryOp;

    NTSTATUS st = pFspFileSystemCreate((PWSTR)L"" FSP_FSCTL_DISK_DEVICE_NAME, &vp, &iface, &g_fs);
    if (st != STATUS_SUCCESS || !g_fs) {
        std::fwprintf(stderr, L"[MTPDrive] FspFileSystemCreate failed: 0x%08X\n", (unsigned)st);
        return 1;
    }

    pFspFileSystemSetOperationGuardStrategyF(g_fs, FSP_FILE_SYSTEM_OPERATION_GUARD_STRATEGY_FINE);

    st = pFspFileSystemSetMountPoint(g_fs, (PWSTR)mountPoint.c_str());
    if (st != STATUS_SUCCESS) {
        std::fwprintf(stderr, L"[MTPDrive] SetMountPoint(%ls) failed: 0x%08X\n", mountPoint.c_str(), (unsigned)st);
        pFspFileSystemDelete(g_fs);
        return 1;
    }

    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);

    st = pFspFileSystemStartDispatcher(g_fs, 0);
    if (st != STATUS_SUCCESS) {
        std::fwprintf(stderr, L"[MTPDrive] StartDispatcher failed: 0x%08X\n", (unsigned)st);
        pFspFileSystemRemoveMountPoint(g_fs);
        pFspFileSystemDelete(g_fs);
        return 1;
    }

    std::wprintf(L"[MTPDrive] Mounted at %ls\\\n", mountPoint.c_str());
    fflush(stdout);

    std::thread hookThread;
    if (enablePasteHook) {
        hookThread = std::thread(pasteHookThreadMain);
    }

    while (g_running) {
        Sleep(250);
    }

    if (g_hookHwnd) PostMessageW(g_hookHwnd, WM_CLOSE, 0, 0);
    if (hookThread.joinable()) hookThread.join();

    pFspFileSystemRemoveMountPoint(g_fs);
    pFspFileSystemStopDispatcher(g_fs);
    pFspFileSystemDelete(g_fs);
    if (g_worldSD) LocalFree(g_worldSD);
    CoUninitialize();
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR cmdLine, int nShow) {
    (void)hInst;
    (void)hPrev;
    (void)cmdLine;
    (void)nShow;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int rc = runMain(argc, argv);
    if (argv) LocalFree(argv);
    return rc;
}
