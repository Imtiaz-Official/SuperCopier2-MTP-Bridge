#pragma once

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sc2 {

static const wchar_t API_ID[]          = L"SuperCopier2 API";
static const wchar_t MUTEX_ID[]        = L"Mutex";
static const wchar_t FILEMAPPING_ID[]  = L"FileMapping";
static const wchar_t CLIENTEVENT_ID[]  = L"ClientEvent";
static const wchar_t APIEVENT_ID[]     = L"APIEvent";
static const int FILEMAPPING_SIZE      = 128 * 1024;
static const DWORD API_TIMEOUT_MS      = 1500;
static const int INVALID_SC_HANDLE     = -1;

enum ApiFunc : int {
    afNone             = 0,
    afObjectFree       = 1,
    afGetLastError     = 2,
    afErrorMessage     = 3,
    afObjectExists     = 4,
    afGetLocString     = 5,
    afNewBaseList      = 10,
    afBaselistAddItem  = 11,
    afIsEnabled        = 20,
    afProcessBaseList  = 21,
    afIsSameVolumeMove = 22,
    afNewCopy          = 30,
    afCopyAddBaseList  = 31
};

inline std::wstring makeObjName(const wchar_t* kind) {
    wchar_t uname[256]{};
    DWORD sz = 256;
    if (!GetUserNameW(uname, &sz) || !uname[0]) return L"";
    return std::wstring(API_ID) + L" " + kind + L" " + uname;
}

inline bool isMutexPresent() {
    std::wstring mname = makeObjName(MUTEX_ID);
    if (mname.empty()) return false;
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, mname.c_str());
    if (!h) return false;
    CloseHandle(h);
    return true;
}

class Client {
    HANDLE fMutex = nullptr;
    HANDLE fMap = nullptr;
    HANDLE fClientEv = nullptr;
    HANDLE fApiEv = nullptr;
    uint8_t* fView = nullptr;
    int fPos = 0;

    void writeInt(int v) {
        if (fPos + (int)sizeof(int) <= FILEMAPPING_SIZE) {
            std::memcpy(fView + fPos, &v, sizeof(v));
            fPos += sizeof(v);
        }
    }

    void writeWStr(const std::wstring& s) {
        int len = (int)s.size();
        writeInt(len);
        int bytes = len * (int)sizeof(wchar_t);
        if (bytes > 0 && fPos + bytes <= FILEMAPPING_SIZE) {
            std::memcpy(fView + fPos, s.data(), bytes);
            fPos += bytes;
        }
    }

    int readInt() {
        int v = 0;
        if (fPos + (int)sizeof(int) <= FILEMAPPING_SIZE) {
            std::memcpy(&v, fView + fPos, sizeof(v));
            fPos += sizeof(v);
        }
        return v;
    }

    std::wstring readWStr() {
        int len = readInt();
        if (len <= 0 || len > 16384 || fPos + len * (int)sizeof(wchar_t) > FILEMAPPING_SIZE) {
            return L"";
        }
        std::wstring s(len, L'\0');
        std::memcpy(&s[0], fView + fPos, len * sizeof(wchar_t));
        fPos += len * (int)sizeof(wchar_t);
        return s;
    }

    bool call(ApiFunc fn) {
        if (WaitForSingleObject(fMutex, API_TIMEOUT_MS) != WAIT_OBJECT_0) return false;
        fPos = 0;
        writeInt((int)fn);
        return true;
    }

    bool sendAndWait() {
        SetEvent(fClientEv);
        DWORD wr = WaitForSingleObject(fApiEv, API_TIMEOUT_MS);
        fPos = 0;
        if (wr != WAIT_OBJECT_0) {
            ResetEvent(fClientEv);
            return false;
        }
        return true;
    }

    void endCall() {
        fPos = 0;
        writeInt((int)afGetLastError);
        sendAndWait();
        ReleaseMutex(fMutex);
    }

public:
    ~Client() { disconnect(); }

    bool connect() {
        if (fView) return true;
        std::wstring mName = makeObjName(MUTEX_ID);
        std::wstring fName = makeObjName(FILEMAPPING_ID);
        std::wstring cName = makeObjName(CLIENTEVENT_ID);
        std::wstring aName = makeObjName(APIEVENT_ID);
        if (mName.empty()) return false;

        fMutex = OpenMutexW(MUTEX_ALL_ACCESS, FALSE, mName.c_str());
        if (!fMutex) return false;
        fMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, fName.c_str());
        if (!fMap) { disconnect(); return false; }
        fClientEv = OpenEventW(EVENT_ALL_ACCESS, FALSE, cName.c_str());
        if (!fClientEv) { disconnect(); return false; }
        fApiEv = OpenEventW(EVENT_ALL_ACCESS, FALSE, aName.c_str());
        if (!fApiEv) { disconnect(); return false; }

        fView = (uint8_t*)MapViewOfFile(fMap, FILE_MAP_ALL_ACCESS, 0, 0, FILEMAPPING_SIZE);
        if (!fView) { disconnect(); return false; }
        return true;
    }

    void disconnect() {
        if (fView) { UnmapViewOfFile(fView); fView = nullptr; }
        if (fApiEv) { CloseHandle(fApiEv); fApiEv = nullptr; }
        if (fClientEv) { CloseHandle(fClientEv); fClientEv = nullptr; }
        if (fMap) { CloseHandle(fMap); fMap = nullptr; }
        if (fMutex) { CloseHandle(fMutex); fMutex = nullptr; }
    }

    bool isAlive() {
        if (!fView) return false;
        if (!call(afNone)) return false;
        SetEvent(fClientEv);
        bool ok = (WaitForSingleObject(fApiEv, 500) == WAIT_OBJECT_0);
        if (!ok) ResetEvent(fClientEv);
        ReleaseMutex(fMutex);
        return ok;
    }

    bool isEnabled() {
        if (!call(afIsEnabled)) return false;
        bool ok = sendAndWait();
        int res = ok ? readInt() : 0;
        endCall();
        return res != 0;
    }

    std::wstring getLocString(int id) {
        if (!call(afGetLocString)) return L"";
        writeInt(id);
        std::wstring s;
        if (sendAndWait()) s = readWStr();
        endCall();
        return s;
    }

    int newBaseList() {
        if (!call(afNewBaseList)) return INVALID_SC_HANDLE;
        int h = sendAndWait() ? readInt() : INVALID_SC_HANDLE;
        endCall();
        return h;
    }

    void baselistAddItem(int handle, const std::wstring& item) {
        if (!call(afBaselistAddItem)) return;
        writeInt(handle);
        writeWStr(item);
        sendAndWait();
        endCall();
    }

    void objectFree(int handle) {
        if (handle == INVALID_SC_HANDLE) return;
        if (!call(afObjectFree)) return;
        writeInt(handle);
        sendAndWait();
        endCall();
    }

    bool isSameVolumeMove(int handle, const std::wstring& dest) {
        if (handle == INVALID_SC_HANDLE) return false;
        if (!call(afIsSameVolumeMove)) return false;
        writeInt(handle);
        writeWStr(dest);
        bool ok = sendAndWait();
        int res = ok ? readInt() : 0;
        endCall();
        return res != 0;
    }

    int processBaseList(int handle, int op, const std::wstring& dest) {
        if (handle == INVALID_SC_HANDLE) return INVALID_SC_HANDLE;
        if (!call(afProcessBaseList)) return INVALID_SC_HANDLE;
        writeInt(handle);
        writeInt(op);
        writeWStr(dest);
        int res = sendAndWait() ? readInt() : INVALID_SC_HANDLE;
        endCall();
        return res;
    }
};

inline bool sendTransfer(const std::vector<std::wstring>& sources, const std::wstring& dest, bool isMove) {
    if (sources.empty() || dest.empty()) return false;
    Client c;
    if (!c.connect() || !c.isAlive()) return false;
    int list = c.newBaseList();
    if (list == INVALID_SC_HANDLE) return false;
    for (const auto& s : sources) {
        c.baselistAddItem(list, s);
    }
    int wt = c.processBaseList(list, isMove ? FO_MOVE : FO_COPY, dest);
    if (wt == INVALID_SC_HANDLE) {
        c.objectFree(list);
        return false;
    }
    return true;
}

} // namespace sc2
