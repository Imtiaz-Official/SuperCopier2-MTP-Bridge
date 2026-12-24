#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <algorithm>

namespace adb {

inline std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &out[0], len, nullptr, nullptr);
    return out;
}

inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (len <= 0) return L"";
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], len);
    return out;
}

inline std::string winNormToSdcardUtf8(const std::wstring& normPath) {
    if (normPath == L"\\") return "/sdcard";
    std::wstring p = normPath;
    for (wchar_t& c : p) {
        if (c == L'\\') c = L'/';
    }
    if (p.front() != L'/') p.insert(p.begin(), L'/');
    return "/sdcard" + wideToUtf8(p);
}

inline std::string shQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

inline uint64_t unixToFileTime(int64_t sec) {
    if (sec <= 0) {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        ULARGE_INTEGER ui{};
        ui.LowPart = ft.dwLowDateTime;
        ui.HighPart = ft.dwHighDateTime;
        return ui.QuadPart;
    }
    return ((uint64_t)sec + 11644473600ULL) * 10000000ULL;
}

inline void ensureWsaInit() {
    static struct WsaOnce {
        WsaOnce() {
            WSADATA wsa{};
            WSAStartup(MAKEWORD(2, 2), &wsa);
        }
    } once;
    (void)once;
}

inline bool recvAll(SOCKET sock, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < len) {
        int r = recv(sock, (char*)(p + got), (int)(len - got), 0);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

inline bool sendAll(SOCKET sock, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0;
    while (sent < len) {
        int s = send(sock, (const char*)(p + sent), (int)(len - sent), 0);
        if (s <= 0) return false;
        sent += (size_t)s;
    }
    return true;
}

inline SOCKET connectAdbServer(bool allowStartServer = true) {
    ensureWsaInit();
    auto tryConnect = []() -> SOCKET {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) return INVALID_SOCKET;
        DWORD timeoutMs = 15000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
        BOOL nodelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
        int rcvBuf = 4 * 1024 * 1024;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvBuf, sizeof(rcvBuf));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(5037);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, (sockaddr*)&addr, sizeof(addr)) != 0) {
            closesocket(s);
            return INVALID_SOCKET;
        }
        return s;
    };

    SOCKET s = tryConnect();
    if (s == INVALID_SOCKET && allowStartServer) {
        static std::mutex startMtx;
        std::lock_guard<std::mutex> lk(startMtx);
        s = tryConnect();
        if (s == INVALID_SOCKET) {
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            wchar_t cmd[] = L"\"C:\\adb\\adb.exe\" start-server";
            if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                WaitForSingleObject(pi.hProcess, 6000);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
            s = tryConnect();
        }
    }
    return s;
}

inline bool sendAdbPacket(SOCKET s, const std::string& cmd) {
    char hdr[5]{};
    snprintf(hdr, sizeof(hdr), "%04x", (unsigned)cmd.size());
    if (!sendAll(s, hdr, 4)) return false;
    if (!cmd.empty() && !sendAll(s, cmd.data(), cmd.size())) return false;

    char reply[4]{};
    if (!recvAll(s, reply, 4)) return false;
    if (memcmp(reply, "OKAY", 4) == 0) return true;
    if (memcmp(reply, "FAIL", 4) == 0) {
        char lenBuf[5]{};
        if (recvAll(s, lenBuf, 4)) {
            unsigned elen = 0;
            sscanf(lenBuf, "%04x", &elen);
            if (elen > 0 && elen < 4096) {
                std::string dummy(elen, '\0');
                recvAll(s, &dummy[0], elen);
            }
        }
    }
    return false;
}

inline SOCKET openTransportSync() {
    SOCKET s = connectAdbServer(true);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    if (!sendAdbPacket(s, "host:transport-any") || !sendAdbPacket(s, "sync:")) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

inline bool runExecCommand(const std::string& cmd, std::string& outBytes) {
    outBytes.clear();
    SOCKET s = connectAdbServer(true);
    if (s == INVALID_SOCKET) return false;
    if (!sendAdbPacket(s, "host:transport-any") || !sendAdbPacket(s, "exec:" + cmd)) {
        closesocket(s);
        return false;
    }
    char buf[16384];
    while (true) {
        int r = recv(s, buf, sizeof(buf), 0);
        if (r <= 0) break;
        outBytes.append(buf, (size_t)r);
    }
    closesocket(s);
    return true;
}

inline bool isDeviceConnected() {
    SOCKET s = openTransportSync();
    if (s == INVALID_SOCKET) return false;
    closesocket(s);
    return true;
}

struct StatInfo {
    bool exists = false;
    bool isDir = false;
    uint64_t size = 0;
    uint64_t writeTime = 0;
    uint64_t ino = 1;
};

struct DirEntry {
    std::wstring name;
    bool isDir = false;
    uint64_t size = 0;
    uint64_t writeTime = 0;
    uint64_t ino = 1;
};

inline bool sendSyncReq(SOCKET s, const char tag[4], const std::string& path) {
    uint32_t len = (uint32_t)path.size();
    uint8_t hdr[8];
    memcpy(hdr, tag, 4);
    memcpy(hdr + 4, &len, 4);
    return sendAll(s, hdr, 8) && (len == 0 || sendAll(s, path.data(), len));
}

inline bool statPath(const std::string& remotePath, StatInfo& out) {
    out = StatInfo{};
    SOCKET s = openTransportSync();
    if (s == INVALID_SOCKET) return false;
    if (!sendSyncReq(s, "STA2", remotePath)) {
        closesocket(s);
        return false;
    }
    uint8_t pkt[72]{};
    if (!recvAll(s, pkt, 72)) {
        closesocket(s);
        return false;
    }
    closesocket(s);
    if (memcmp(pkt, "STA2", 4) != 0) return false;

    uint32_t err = 0, mode = 0;
    uint64_t ino = 0, sz = 0;
    int64_t mtime = 0;
    memcpy(&err, pkt + 4, 4);
    memcpy(&ino, pkt + 16, 8);
    memcpy(&mode, pkt + 24, 4);
    memcpy(&sz, pkt + 40, 8);
    memcpy(&mtime, pkt + 56, 8);
    if (err != 0 || mode == 0) {
        out.exists = false;
        return true;
    }
    out.exists = true;
    out.isDir = ((mode & 0xF000u) == 0x4000u);
    out.size = out.isDir ? 0 : sz;
    out.writeTime = unixToFileTime(mtime);
    out.ino = ino ? ino : 1;
    return true;
}

inline bool listDirectory(const std::string& remoteDir, std::vector<DirEntry>& entries) {
    entries.clear();
    SOCKET s = openTransportSync();
    if (s == INVALID_SOCKET) return false;
    if (!sendSyncReq(s, "LIS2", remoteDir)) {
        closesocket(s);
        return false;
    }
    while (true) {
        char tag[4]{};
        if (!recvAll(s, tag, 4)) {
            closesocket(s);
            return false;
        }
        if (memcmp(tag, "DONE", 4) == 0) {
            uint8_t tail[72]{};
            recvAll(s, tail, 72);
            break;
        }
        if (memcmp(tag, "DNT2", 4) != 0) {
            closesocket(s);
            return false;
        }
        uint8_t buf[72]{};
        if (!recvAll(s, buf, 72)) {
            closesocket(s);
            return false;
        }
        uint32_t mode = 0, nameLen = 0;
        uint64_t ino = 0, sz = 0;
        int64_t mtime = 0;
        memcpy(&ino, buf + 12, 8);
        memcpy(&mode, buf + 20, 4);
        memcpy(&sz, buf + 36, 8);
        memcpy(&mtime, buf + 52, 8);
        memcpy(&nameLen, buf + 68, 4);
        if (nameLen > 4096) {
            closesocket(s);
            return false;
        }
        std::string nameUtf8(nameLen, '\0');
        if (nameLen > 0 && !recvAll(s, &nameUtf8[0], nameLen)) {
            closesocket(s);
            return false;
        }
        if (nameUtf8 == "." || nameUtf8 == "..") continue;
        DirEntry e;
        e.name = utf8ToWide(nameUtf8);
        e.isDir = ((mode & 0xF000u) == 0x4000u);
        e.size = e.isDir ? 0 : sz;
        e.writeTime = unixToFileTime(mtime);
        e.ino = ino ? ino : 2;
        if (!e.name.empty()) entries.push_back(std::move(e));
    }
    closesocket(s);
    return true;
}

class RecvStream {
public:
    static constexpr size_t RING_CAP = 16 * 1024 * 1024;

    SOCKET sock = INVALID_SOCKET;
    uint64_t streamPos = 0;

    std::mutex mtx;
    std::condition_variable cvData;
    std::condition_variable cvSpace;
    std::vector<uint8_t> ring;
    size_t head = 0;
    size_t tail = 0;
    size_t used = 0;
    bool stopFlag = false;
    bool eof = false;
    bool errFlag = false;
    std::thread bgThread;

    ~RecvStream() { close(); }

    void bgLoop() {
        std::vector<uint8_t> tmp;
        while (true) {
            {
                std::lock_guard<std::mutex> lk(mtx);
                if (stopFlag) break;
            }
            char tag[4]{};
            uint32_t len = 0;
            if (!recvAll(sock, tag, 4) || !recvAll(sock, &len, 4)) {
                std::lock_guard<std::mutex> lk(mtx);
                if (!stopFlag) errFlag = true;
                eof = true;
                cvData.notify_all();
                break;
            }
            if (memcmp(tag, "DONE", 4) == 0) {
                std::lock_guard<std::mutex> lk(mtx);
                eof = true;
                cvData.notify_all();
                break;
            }
            if (memcmp(tag, "DATA", 4) != 0 || len > 2 * 1024 * 1024) {
                std::lock_guard<std::mutex> lk(mtx);
                errFlag = true;
                eof = true;
                cvData.notify_all();
                break;
            }
            if (len == 0) continue;
            tmp.resize(len);
            if (!recvAll(sock, tmp.data(), len)) {
                std::lock_guard<std::mutex> lk(mtx);
                if (!stopFlag) errFlag = true;
                eof = true;
                cvData.notify_all();
                break;
            }

            std::unique_lock<std::mutex> lk(mtx);
            cvSpace.wait(lk, [&]() { return (RING_CAP - used >= len) || stopFlag; });
            if (stopFlag) break;

            size_t first = std::min<size_t>(len, RING_CAP - tail);
            memcpy(ring.data() + tail, tmp.data(), first);
            if (len > first) {
                memcpy(ring.data(), tmp.data() + first, len - first);
            }
            tail = (tail + len) % RING_CAP;
            used += len;
            cvData.notify_all();
        }
    }

    void close() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            stopFlag = true;
        }
        if (sock != INVALID_SOCKET) {
            shutdown(sock, SD_BOTH);
        }
        cvSpace.notify_all();
        cvData.notify_all();
        if (bgThread.joinable()) {
            bgThread.join();
        }
        if (sock != INVALID_SOCKET) {
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
        ring.clear();
        ring.shrink_to_fit();
        head = tail = used = 0;
        streamPos = 0;
        stopFlag = eof = errFlag = false;
    }

    bool open(const std::string& remotePath) {
        close();
        sock = openTransportSync();
        if (sock == INVALID_SOCKET) return false;
        if (!sendSyncReq(sock, "RECV", remotePath)) {
            close();
            return false;
        }
        ring.resize(RING_CAP);
        head = tail = used = 0;
        streamPos = 0;
        stopFlag = eof = errFlag = false;
        bgThread = std::thread(&RecvStream::bgLoop, this);
        return true;
    }

    bool readNext(uint8_t* dst, ULONG want, ULONG& gotOut) {
        gotOut = 0;
        std::unique_lock<std::mutex> lk(mtx);
        while (gotOut < want) {
            cvData.wait(lk, [&]() { return used > 0 || eof || errFlag || stopFlag; });
            if (used == 0) break;

            size_t avail = used;
            size_t need = (size_t)(want - gotOut);
            size_t take = std::min(avail, need);

            size_t first = std::min(take, RING_CAP - head);
            memcpy(dst + gotOut, ring.data() + head, first);
            if (take > first) {
                memcpy(dst + gotOut + first, ring.data(), take - first);
            }
            head = (head + take) % RING_CAP;
            used -= take;
            gotOut += (ULONG)take;
            streamPos += take;
            cvSpace.notify_one();
        }
        return !errFlag || gotOut > 0;
    }

    bool skipForward(uint64_t bytes) {
        std::vector<uint8_t> tmp(65536);
        while (bytes > 0) {
            ULONG want = (ULONG)std::min<uint64_t>(bytes, tmp.size());
            ULONG got = 0;
            if (!readNext(tmp.data(), want, got) || got == 0) return false;
            bytes -= got;
        }
        return true;
    }
};

inline bool readRangeRandomExec(const std::string& remotePath, uint64_t offset, ULONG length, uint8_t* dst, ULONG& gotOut) {
    gotOut = 0;
    uint64_t bs = 4096;
    uint64_t skipBlocks = offset / bs;
    uint64_t lead = offset % bs;
    uint64_t totalNeed = lead + length;
    uint64_t blockCount = (totalNeed + bs - 1) / bs;

    char cmd[2048]{};
    snprintf(cmd, sizeof(cmd), "dd if=%s bs=4096 skip=%llu count=%llu 2>/dev/null",
             shQuote(remotePath).c_str(),
             (unsigned long long)skipBlocks,
             (unsigned long long)blockCount);
    std::string raw;
    if (!runExecCommand(cmd, raw)) return false;
    if (raw.size() <= lead) return true;
    size_t avail = raw.size() - (size_t)lead;
    size_t take = std::min<size_t>(avail, (size_t)length);
    memcpy(dst, raw.data() + lead, take);
    gotOut = (ULONG)take;
    return true;
}

inline bool sendFile(const std::wstring& localTempPath, const std::string& remotePath) {
    HANDLE hSrc = CreateFileW(localTempPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hSrc == INVALID_HANDLE_VALUE) return false;

    SOCKET s = openTransportSync();
    if (s == INVALID_SOCKET) {
        CloseHandle(hSrc);
        return false;
    }

    std::string spec = remotePath + ",0644";
    if (!sendSyncReq(s, "SEND", spec)) {
        closesocket(s);
        CloseHandle(hSrc);
        return false;
    }

    std::vector<uint8_t> chunk(65536 + 8);
    memcpy(chunk.data(), "DATA", 4);
    DWORD br = 0;
    bool ok = true;
    while (ReadFile(hSrc, chunk.data() + 8, 65536, &br, nullptr) && br > 0) {
        uint32_t sz = (uint32_t)br;
        memcpy(chunk.data() + 4, &sz, 4);
        if (!sendAll(s, chunk.data(), 8 + br)) {
            ok = false;
            break;
        }
    }
    CloseHandle(hSrc);

    if (ok) {
        uint32_t mtime = (uint32_t)time(nullptr);
        uint8_t done[8];
        memcpy(done, "DONE", 4);
        memcpy(done + 4, &mtime, 4);
        ok = sendAll(s, done, 8);
    }
    if (ok) {
        uint8_t reply[8]{};
        if (recvAll(s, reply, 8)) {
            ok = (memcmp(reply, "OKAY", 4) == 0);
        } else {
            ok = false;
        }
    }
    closesocket(s);
    return ok;
}

} // namespace adb
