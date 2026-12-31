#include "pscordia/platform/ps4_daemon_installer.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/ipc/ipc_protocol.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace pscordia {

namespace {

constexpr const char* kBundledDaemonBin = "/app0/assets/daemon/eboot.bin";
constexpr const char* kBundledDaemonSfo = "/app0/assets/daemon/param.sfo";
constexpr const char* kBundledPluginBin = "/app0/assets/plugins/pscordia_audio.prx";
constexpr const char* kRemotePluginsIni = "/data/GoldHEN/plugins.ini";

int64_t nowMonotonicMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool deadlineExceeded(int64_t deadlineMs) {
    return deadlineMs > 0 && nowMonotonicMs() >= deadlineMs;
}

std::string trimWhitespace(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return s.substr(b, e - b);
}

std::string toLowerAsciiCopy(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool containsPermissionHint(const std::string& reply) {
    const std::string low = toLowerAsciiCopy(reply);
    return low.find("denied") != std::string::npos ||
           low.find("permission") != std::string::npos ||
           low.find("access") != std::string::npos ||
           low.find("forbidden") != std::string::npos ||
           low.find("not allowed") != std::string::npos;
}

bool containsMissingHint(const std::string& reply) {
    const std::string low = toLowerAsciiCopy(reply);
    return low.find("not found") != std::string::npos ||
           low.find("no such") != std::string::npos ||
           low.find("does not exist") != std::string::npos ||
           low.find("cannot find") != std::string::npos ||
           low.find("file unavailable") != std::string::npos;
}

bool isPs4SelfFile(const char* localPath) {
    if (!localPath || !*localPath) {
        return false;
    }
    std::ifstream in(localPath, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    unsigned char magic[4] {};
    in.read(reinterpret_cast<char*>(magic), 4);
    return in.gcount() == 4 &&
           magic[0] == 0x4F && magic[1] == 0x15 && magic[2] == 0x3D && magic[3] == 0x1D;
}

uint64_t fnv1aInit() {
    return 14695981039346656037ULL;
}

uint64_t fnv1aUpdate(uint64_t hash, const void* data, size_t len) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint64_t>(bytes[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool fileSizeOk(const char* path, size_t minBytes, size_t& outSize) {
    if (!path || !*path) {
        return false;
    }
    struct stat st {};
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    outSize = static_cast<size_t>(st.st_size);
    return outSize >= minBytes;
}

bool waitSocketReady(int fd, bool forWrite, int64_t deadlineMs, int maxSliceMs, int* outErrno = nullptr) {
    if (fd < 0 || fd >= FD_SETSIZE) {
        if (outErrno) *outErrno = EINVAL;
        return false;
    }
    while (true) {
        if (deadlineExceeded(deadlineMs)) {
            if (outErrno) *outErrno = ETIMEDOUT;
            return false;
        }
        int sliceMs = maxSliceMs;
        if (deadlineMs > 0) {
            const int64_t remMs = deadlineMs - nowMonotonicMs();
            if (remMs <= 0) {
                if (outErrno) *outErrno = ETIMEDOUT;
                return false;
            }
            sliceMs = static_cast<int>(std::max<int64_t>(1LL, std::min<int64_t>(remMs, maxSliceMs)));
        }
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        timeval tv {};
        tv.tv_sec = sliceMs / 1000;
        tv.tv_usec = (sliceMs % 1000) * 1000;
        const int rc = select(fd + 1, forWrite ? nullptr : &fds, forWrite ? &fds : nullptr, nullptr, &tv);
        if (rc > 0) {
            return true;
        }
        if (rc < 0 && errno == EINTR) {
            continue;
        }
        if (outErrno) *outErrno = (rc == 0) ? ETIMEDOUT : errno;
        return false;
    }
}

bool applyRemainingSocketTimeout(int fd, int64_t deadlineMs, int maxTimeoutMs) {
    if (deadlineExceeded(deadlineMs)) {
        return false;
    }
    int timeoutMs = maxTimeoutMs;
    if (deadlineMs > 0) {
        const int64_t remMs = deadlineMs - nowMonotonicMs();
        if (remMs <= 0) {
            return false;
        }
        timeoutMs = static_cast<int>(std::max<int64_t>(1LL, std::min<int64_t>(remMs, maxTimeoutMs)));
    }
    timeval tv {};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0) {
        return false;
    }
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0) {
        return false;
    }
    return true;
}

int connectLoopback(uint16_t port, int maxTimeoutMs, int64_t deadlineMs) {
    if (deadlineExceeded(deadlineMs)) {
        return -1;
    }
    int timeoutMs = maxTimeoutMs;
    if (deadlineMs > 0) {
        const int64_t remMs = deadlineMs - nowMonotonicMs();
        if (remMs <= 0) {
            return -1;
        }
        timeoutMs = static_cast<int>(std::max<int64_t>(1LL, std::min<int64_t>(remMs, maxTimeoutMs)));
    }

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
#ifdef SO_NOSIGPIPE
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
#endif

    const int origFlags = fcntl(fd, F_GETFL, 0);
    if (origFlags >= 0) {
        fcntl(fd, F_SETFL, origFlags | O_NONBLOCK);
    }

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc != 0) {
        if (errno != EINPROGRESS && errno != EINTR) {
            close(fd);
            return -1;
        }
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        timeval tv {};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        rc = select(fd + 1, nullptr, &wfds, nullptr, &tv);
        if (rc <= 0) {
            close(fd);
            return -1;
        }
        int soErr = 0;
        socklen_t soLen = sizeof(soErr);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &soLen) < 0 || soErr != 0) {
            close(fd);
            return -1;
        }
    }

    if (origFlags >= 0) {
        fcntl(fd, F_SETFL, origFlags & ~O_NONBLOCK);
    }
    if (!applyRemainingSocketTimeout(fd, deadlineMs, maxTimeoutMs)) {
        close(fd);
        return -1;
    }
    return fd;
}

bool sendAll(int fd, const char* data, size_t len, int64_t deadlineMs, int* outErrno = nullptr) {
    size_t sent = 0;
    while (sent < len) {
        int waitErr = 0;
        if (!waitSocketReady(fd, true, deadlineMs, 5000, &waitErr)) {
            if (outErrno) *outErrno = waitErr;
            return false;
        }
#ifdef MSG_NOSIGNAL
        const ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
#else
        const ssize_t n = send(fd, data + sent, len - sent, 0);
#endif
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        } else {
            if (outErrno) *outErrno = (n < 0) ? errno : EPIPE;
            return false;
        }
    }
    return true;
}

// Strict RFC 959 multiline reply reader: matches the exact starting 3-digit code (FTP-3).
bool readFtpReply(int ctrlFd, int& outCode, std::string& outLine, int64_t deadlineMs) {
    outCode = 0;
    outLine.clear();

    int expectedMultiCode = 0;
    std::string line;
    char ch = 0;
    for (int lineCount = 0; lineCount < 128; ++lineCount) {
        line.clear();
        while (line.size() < 512) {
            if (!waitSocketReady(ctrlFd, false, deadlineMs, 5000)) {
                return false;
            }
            const ssize_t n = recv(ctrlFd, &ch, 1, 0);
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                continue;
            }
            if (n <= 0) {
                return false;
            }
            if (ch == '\n') {
                break;
            }
            if (ch != '\r') {
                line.push_back(ch);
            }
        }
        if (line.size() >= 3 &&
            std::isdigit(static_cast<unsigned char>(line[0])) &&
            std::isdigit(static_cast<unsigned char>(line[1])) &&
            std::isdigit(static_cast<unsigned char>(line[2]))) {
            const int code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
            if (expectedMultiCode == 0) {
                if (line.size() >= 4 && line[3] == '-') {
                    expectedMultiCode = code;
                    continue;
                }
                if (line.size() == 3 || line[3] == ' ') {
                    outCode = code;
                    outLine = line;
                    return true;
                }
            } else if (code == expectedMultiCode && (line.size() == 3 || line[3] == ' ')) {
                outCode = code;
                outLine = line;
                return true;
            }
        }
    }
    return false;
}

bool sendFtpCmd(int ctrlFd, const std::string& cmd, int& outCode, std::string& outReply, int64_t deadlineMs) {
    const std::string wire = cmd + "\r\n";
    if (!sendAll(ctrlFd, wire.data(), wire.size(), deadlineMs)) {
        return false;
    }
    return readFtpReply(ctrlFd, outCode, outReply, deadlineMs);
}

bool ftpLogin(int ctrlFd, int64_t deadlineMs, std::string& outErr) {
    int code = 0;
    std::string reply;
    if (!readFtpReply(ctrlFd, code, reply, deadlineMs) || code != 220) {
        outErr = "Unexpected GoldHEN FTP banner (" + std::to_string(code) + ")";
        return false;
    }
    if (!sendFtpCmd(ctrlFd, "USER anonymous", code, reply, deadlineMs)) {
        outErr = "FTP USER failed";
        return false;
    }
    if (code == 331) {
        if (!sendFtpCmd(ctrlFd, "PASS anonymous", code, reply, deadlineMs)) {
            outErr = "FTP PASS failed";
            return false;
        }
    }
    if (code != 230) {
        outErr = "FTP login rejected (" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

bool parsePasvPort(const std::string& reply, uint16_t& outPort) {
    const size_t lp = reply.find('(');
    const size_t rp = reply.find(')', lp == std::string::npos ? 0 : lp);
    if (lp == std::string::npos || rp == std::string::npos || rp <= lp + 1) {
        return false;
    }
    int h1 = 0, h2 = 0, h3 = 0, h4 = 0, p1 = 0, p2 = 0;
    if (std::sscanf(reply.c_str() + lp + 1, "%d,%d,%d,%d,%d,%d",
                    &h1, &h2, &h3, &h4, &p1, &p2) != 6) {
        return false;
    }
    if (p1 < 0 || p1 > 255 || p2 < 0 || p2 > 255) {
        return false;
    }
    outPort = static_cast<uint16_t>((p1 << 8) | p2);
    return outPort > 0;
}

bool ftpQuerySize(int ctrlFd,
                  const std::string& remotePath,
                  bool& outHasSize,
                  size_t& outSize,
                  int& outCode,
                  std::string& outReply,
                  int64_t deadlineMs) {
    outHasSize = false;
    outSize = 0;
    outCode = 0;
    if (!sendFtpCmd(ctrlFd, "SIZE " + remotePath, outCode, outReply, deadlineMs)) {
        return false;
    }
    if (outCode == 213) {
        const size_t sp = outReply.find(' ');
        if (sp != std::string::npos) {
            const long long sz = std::strtoll(outReply.c_str() + sp + 1, nullptr, 10);
            if (sz >= 0) {
                outHasSize = true;
                outSize = static_cast<size_t>(sz);
                return true;
            }
        }
    }
    return false;
}

enum class RemoteProbeState : uint8_t {
    Present = 0,
    MissingConfirmed = 1,
    Indeterminate = 2
};

// Strict 3-state probe (FTP-1): ONLY unambiguous "not found" 550 becomes MissingConfirmed.
// Permission-denied 550, generic 550, 451, or socket failures are always Indeterminate.
RemoteProbeState ftpProbeRemote3(int ctrlFd,
                                 const std::string& remotePath,
                                 size_t& outSize,
                                 int64_t deadlineMs) {
    outSize = 0;
    bool hasSize = false;
    int code = 0;
    std::string reply;
    const bool ok = ftpQuerySize(ctrlFd, remotePath, hasSize, outSize, code, reply, deadlineMs);
    if (ok && code == 213 && hasSize) {
        return RemoteProbeState::Present;
    }
    if (code == 550 && !containsPermissionHint(reply) && containsMissingHint(reply)) {
        outSize = 0;
        return RemoteProbeState::MissingConfirmed;
    }
    outSize = 0;
    return RemoteProbeState::Indeterminate;
}

enum class FtpRenameOutcome : uint8_t {
    Success = 0,
    RejectedBeforeMove = 1,
    RejectedAtTarget = 2,
    UncertainIo = 3
};

FtpRenameOutcome ftpRenameDetailed(int ctrlFd,
                                   const std::string& from,
                                   const std::string& to,
                                   int64_t deadlineMs) {
    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "RNFR " + from, code, reply, deadlineMs)) {
        return FtpRenameOutcome::UncertainIo;
    }
    if (code != 350) {
        return FtpRenameOutcome::RejectedBeforeMove;
    }
    if (!sendFtpCmd(ctrlFd, "RNTO " + to, code, reply, deadlineMs)) {
        return FtpRenameOutcome::UncertainIo;
    }
    return (code == 250) ? FtpRenameOutcome::Success : FtpRenameOutcome::RejectedAtTarget;
}

bool ftpDeleteChecked(int ctrlFd, const std::string& path, int64_t deadlineMs) {
    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "DELE " + path, code, reply, deadlineMs)) {
        return false;
    }
    return code == 250;
}

void ftpDeleteBestEffort(int ctrlFd, const std::string& path, int64_t deadlineMs) {
    (void)ftpDeleteChecked(ctrlFd, path, deadlineMs);
}

bool uploadFileViaFtp(int ctrlFd,
                      const char* localPath,
                      size_t expectedLocalSize,
                      const std::string& remotePath,
                      int64_t deadlineMs,
                      uint64_t& outHash,
                      std::string& outErr) {
    outHash = fnv1aInit();
    std::ifstream in(localPath, std::ios::binary);
    if (!in.is_open()) {
        outErr = std::string("Cannot open bundled file: ") + localPath;
        return false;
    }

    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "PASV", code, reply, deadlineMs) || code != 227) {
        outErr = "GoldHEN FTP PASV failed (" + std::to_string(code) + ")";
        return false;
    }

    uint16_t dataPort = 0;
    if (!parsePasvPort(reply, dataPort)) {
        outErr = "Invalid PASV reply from GoldHEN FTP";
        return false;
    }

    const int dataFd = connectLoopback(dataPort, 8000, deadlineMs);
    if (dataFd < 0) {
        outErr = "Failed to open FTP data channel on port " + std::to_string(dataPort);
        return false;
    }

    if (!sendFtpCmd(ctrlFd, "STOR " + remotePath, code, reply, deadlineMs) ||
        (code != 150 && code != 125)) {
        close(dataFd);
        outErr = "FTP STOR " + remotePath + " rejected (" + std::to_string(code) + ")";
        return false;
    }

    std::vector<char> buf(32768);
    bool writeOk = true;
    int sendErrno = 0;
    size_t totalSent = 0;
    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            outHash = fnv1aUpdate(outHash, buf.data(), static_cast<size_t>(got));
            if (!sendAll(dataFd, buf.data(), static_cast<size_t>(got), deadlineMs, &sendErrno)) {
                writeOk = false;
                break;
            }
            totalSent += static_cast<size_t>(got);
        }
    }
    const bool readOk = !in.bad() && in.eof() && (totalSent == expectedLocalSize);

    shutdown(dataFd, SHUT_WR);
    close(dataFd);

    const bool gotReply = readFtpReply(ctrlFd, code, reply, deadlineMs);
    if (!gotReply || !writeOk || !readOk || (code != 226 && code != 250)) {
        outErr = "FTP upload incomplete for " + remotePath + " (" + std::to_string(code) +
                 ", sent=" + std::to_string(totalSent) + "/" + std::to_string(expectedLocalSize) +
                 ", w=" + (writeOk ? "1" : "0") + ", r=" + (readOk ? "1" : "0") +
                 ", err=" + std::to_string(sendErrno) + ")";
        return false;
    }
    return true;
}

bool uploadMemoryViaFtp(int ctrlFd,
                        const std::string& data,
                        const std::string& remotePath,
                        int64_t deadlineMs,
                        uint64_t& outHash,
                        std::string& outErr) {
    outHash = fnv1aUpdate(fnv1aInit(), data.data(), data.size());
    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "PASV", code, reply, deadlineMs) || code != 227) {
        outErr = "GoldHEN FTP PASV failed (" + std::to_string(code) + ")";
        return false;
    }
    uint16_t dataPort = 0;
    if (!parsePasvPort(reply, dataPort)) {
        outErr = "Invalid PASV reply from GoldHEN FTP";
        return false;
    }
    const int dataFd = connectLoopback(dataPort, 8000, deadlineMs);
    if (dataFd < 0) {
        outErr = "Failed to open FTP data channel on port " + std::to_string(dataPort);
        return false;
    }
    if (!sendFtpCmd(ctrlFd, "STOR " + remotePath, code, reply, deadlineMs) ||
        (code != 150 && code != 125)) {
        close(dataFd);
        outErr = "FTP STOR " + remotePath + " rejected (" + std::to_string(code) + ")";
        return false;
    }
    const bool writeOk = data.empty() ? true : sendAll(dataFd, data.data(), data.size(), deadlineMs);
    shutdown(dataFd, SHUT_WR);
    close(dataFd);
    if (!readFtpReply(ctrlFd, code, reply, deadlineMs) || !writeOk || (code != 226 && code != 250)) {
        outErr = "FTP upload incomplete for " + remotePath + " (" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

FtpDownloadResult downloadFileViaFtpStrict(int ctrlFd,
                                           const std::string& remotePath,
                                           size_t maxBytes,
                                           int64_t deadlineMs) {
    FtpDownloadResult res;

    bool hasExpectedSize = false;
    size_t expectedSize = 0;
    int sizeCode = 0;
    std::string sizeReply;
    (void)ftpQuerySize(ctrlFd, remotePath, hasExpectedSize, expectedSize, sizeCode, sizeReply, deadlineMs);
    if (hasExpectedSize && expectedSize > maxBytes) {
        res.error = "Remote file exceeds max size (" + std::to_string(expectedSize) + "B)";
        return res;
    }
    if (sizeCode == 550 && containsPermissionHint(sizeReply)) {
        res.error = "FTP permission denied on SIZE " + remotePath;
        return res;
    }

    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "PASV", code, reply, deadlineMs) || code != 227) {
        res.error = "GoldHEN FTP PASV failed (" + std::to_string(code) + ")";
        return res;
    }
    uint16_t dataPort = 0;
    if (!parsePasvPort(reply, dataPort)) {
        res.error = "Invalid PASV reply from GoldHEN FTP";
        return res;
    }
    const int dataFd = connectLoopback(dataPort, 5000, deadlineMs);
    if (dataFd < 0) {
        res.error = "Failed to open FTP data channel on port " + std::to_string(dataPort);
        return res;
    }
    if (!sendFtpCmd(ctrlFd, "RETR " + remotePath, code, reply, deadlineMs)) {
        close(dataFd);
        res.error = "FTP RETR " + remotePath + " failed";
        return res;
    }
    if (code == 550) {
        close(dataFd);
        // Only treat 550 as MissingConfirmed if SIZE also reported 550 without permission hints (FTP-1).
        if (!hasExpectedSize && sizeCode == 550 &&
            !containsPermissionHint(sizeReply) && !containsPermissionHint(reply)) {
            res.status = FtpDownloadStatus::MissingConfirmed;
            return res;
        }
        res.status = FtpDownloadStatus::Error;
        res.error = "FTP RETR 550 ambiguous/denied for " + remotePath;
        return res;
    }
    if (code != 150 && code != 125) {
        close(dataFd);
        res.error = "FTP RETR " + remotePath + " rejected (" + std::to_string(code) + ")";
        return res;
    }

    // Strict EOF check: ONLY recv() == 0 is clean EOF; timeout/RST always fails (FTP-1).
    char buf[4096];
    bool cleanEof = false;
    bool ioErr = false;
    bool overflow = false;
    while (true) {
        if (!waitSocketReady(dataFd, false, deadlineMs, 5000)) {
            ioErr = true;
            break;
        }
        const ssize_t n = recv(dataFd, buf, sizeof(buf), 0);
        if (n > 0) {
            if (res.data.size() + static_cast<size_t>(n) > maxBytes) {
                overflow = true;
                break;
            }
            res.data.append(buf, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) {
            cleanEof = true;
            break;
        }
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
        }
        ioErr = true;
        break;
    }
    close(dataFd);

    int finalCode = 0;
    std::string finalReply;
    const bool gotFinal = readFtpReply(ctrlFd, finalCode, finalReply, deadlineMs);
    if (!gotFinal || !cleanEof || ioErr || overflow || (finalCode != 226 && finalCode != 250)) {
        res.data.clear();
        res.status = FtpDownloadStatus::Error;
        res.error = overflow
            ? ("FTP file exceeded max size for " + remotePath)
            : ("FTP download incomplete/error for " + remotePath + " (" + std::to_string(finalCode) + ")");
        return res;
    }
    if (hasExpectedSize && res.data.size() != expectedSize) {
        res.data.clear();
        res.status = FtpDownloadStatus::Error;
        res.error = "FTP size mismatch for " + remotePath;
        return res;
    }
    res.status = FtpDownloadStatus::Complete;
    return res;
}

std::string parentDirOf(const std::string& path) {
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0) {
        return "";
    }
    return path.substr(0, slash);
}

struct StagedSwap {
    std::string target;
    std::string tmpPath;
    std::string bakPath;
    size_t expectedSize = 0;
    uint64_t expectedHash = 0;
    bool isSelfBinary = false;
    bool checkOriginHash = false;
    bool checkOriginExistence = false;
    bool expectedInitialTargetExists = false;
    bool expectedInitialBakExists = false;
    size_t originExpectedSize = 0;
    uint64_t originExpectedHash = 0;
    bool verifyFinalHash = false;
    bool hadOriginal = false;
    size_t origSize = 0;
    bool hadPreExistingBak = false;
    size_t preBakSize = 0;
    bool movedToBak = false;
    bool bakUncertain = false;
    bool promoted = false;
    bool promoteRejected = false;
    bool promoteUncertain = false;
    bool restoredFromBak = false;
};

}  // namespace

std::string mergeGoldHenPluginsIni(const std::string& existingIni, const std::string& pluginPath) {
    std::string body = existingIni;
    std::string bom;
    if (body.size() >= 3 &&
        static_cast<unsigned char>(body[0]) == 0xEF &&
        static_cast<unsigned char>(body[1]) == 0xBB &&
        static_cast<unsigned char>(body[2]) == 0xBF) {
        bom = body.substr(0, 3);
        body.erase(0, 3);
    }

    const bool useCrlf = (body.find("\r\n") != std::string::npos);
    const std::string eol = useCrlf ? "\r\n" : "\n";

    std::vector<std::string> lines;
    {
        std::string cur;
        for (char c : body) {
            if (c == '\r') {
                continue;
            }
            if (c == '\n') {
                lines.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        if (!cur.empty()) {
            lines.push_back(cur);
        }
    }

    const std::string targetTrim = trimWhitespace(pluginPath);
    bool hasDefaultSection = false;
    bool inDefault = false;
    size_t defaultInsertPos = 0;

    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trimWhitespace(lines[i]);
        if (t.empty() || t.front() == '#' || t.front() == ';') {
            if (inDefault && !t.empty()) {
                defaultInsertPos = i + 1;
            }
            continue;
        }
        if (t.front() == '[') {
            const size_t closeBr = t.find(']');
            if (closeBr != std::string::npos && closeBr >= 2u) {
                const std::string afterBr = trimWhitespace(t.substr(closeBr + 1u));
                if (afterBr.empty() || afterBr.front() == ';' || afterBr.front() == '#') {
                    inDefault = false;
                    const std::string secLower = toLowerAsciiCopy(trimWhitespace(t.substr(1, closeBr - 1)));
                    if (secLower == "default") {
                        hasDefaultSection = true;
                        inDefault = true;
                        defaultInsertPos = i + 1;
                    }
                    continue;
                }
            }
        }
        if (inDefault) {
            defaultInsertPos = i + 1;
            if (t == targetTrim) {
                std::string out = bom;
                for (const auto& l : lines) {
                    out += l;
                    out += eol;
                }
                return out;
            }
        }
    }

    if (!hasDefaultSection) {
        if (!lines.empty() && !trimWhitespace(lines.back()).empty()) {
            lines.emplace_back("");
        }
        lines.emplace_back("[default]");
        lines.push_back(targetTrim);
    } else {
        lines.insert(lines.begin() + static_cast<ptrdiff_t>(defaultInsertPos), targetTrim);
    }

    std::string out = bom;
    for (const auto& l : lines) {
        out += l;
        out += eol;
    }
    return out;
}

DaemonInstallReceipt readInstalledDaemonReceipt(const char* markerPath) {
    DaemonInstallReceipt rec;
    if (!markerPath || !*markerPath) {
        return rec;
    }
    std::ifstream in(markerPath);
    if (!in.is_open()) {
        return rec;
    }
    std::string line;
    while (std::getline(in, line)) {
        const std::string trimmed = trimWhitespace(line);
        constexpr const char* kVerPrefix = "VERSION=";
        constexpr const char* kInstPrefix = "INSTANCE=";
        if (trimmed.rfind(kVerPrefix, 0) == 0) {
            rec.version = trimWhitespace(trimmed.substr(std::strlen(kVerPrefix)));
        } else if (trimmed.rfind(kInstPrefix, 0) == 0) {
            rec.instanceId = trimWhitespace(trimmed.substr(std::strlen(kInstPrefix)));
        }
    }
    return rec;
}

std::string readInstalledDaemonReceiptVersion(const char* markerPath) {
    return readInstalledDaemonReceipt(markerPath).version;
}

FtpDownloadResult ftpDownloadFromLoopback(uint16_t port,
                                          const std::string& remotePath,
                                          size_t maxBytes,
                                          int totalTimeoutSec) {
    FtpDownloadResult res;
    const int64_t deadlineMs = nowMonotonicMs() + static_cast<int64_t>(totalTimeoutSec) * 1000LL;
    const int ctrlFd = connectLoopback(port, 5000, deadlineMs);
    if (ctrlFd < 0) {
        res.error = "Loopback FTP connection failed";
        return res;
    }
    std::string loginErr;
    if (!ftpLogin(ctrlFd, deadlineMs, loginErr)) {
        close(ctrlFd);
        res.error = loginErr;
        return res;
    }
    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "TYPE I", code, reply, deadlineMs) || code != 200) {
        close(ctrlFd);
        res.error = "FTP TYPE I rejected (" + std::to_string(code) + ")";
        return res;
    }
    res = downloadFileViaFtpStrict(ctrlFd, remotePath, maxBytes, deadlineMs);
    (void)sendFtpCmd(ctrlFd, "QUIT", code, reply, deadlineMs);
    close(ctrlFd);
    return res;
}

bool installDaemonViaFtpCustom(const DaemonInstallSpec& spec,
                               std::string& outMessage,
                               bool spanish,
                               const std::atomic<bool>* cancelFlag) {
    size_t binSize = 0;
    size_t sfoSize = 0;
    if (!fileSizeOk(spec.localDaemonBin.c_str(), 1u, binSize) ||
        !fileSizeOk(spec.localDaemonSfo.c_str(), 1u, sfoSize)) {
        outMessage = spanish
            ? "Este PKG no incluye los archivos del daemon (/app0/assets/daemon)."
            : "Bundled daemon files missing in /app0/assets/daemon.";
        PSC_LOG_ERROR("DMN-INST", outMessage);
        return false;
    }

    size_t pluginSize = 0;
    const bool hasPlugin = !spec.localPluginBin.empty() &&
                           fileSizeOk(spec.localPluginBin.c_str(), 1u, pluginSize);
    const int64_t deadlineMs = nowMonotonicMs() + static_cast<int64_t>(std::max(5, spec.totalTimeoutSec)) * 1000LL;
    const std::string tmpSuffix =
        ".psc_tmp_" + std::to_string(nowMonotonicMs()) + "_" + std::to_string(static_cast<long long>(getpid()));

    auto isCancelled = [&]() -> bool {
        return cancelFlag && cancelFlag->load(std::memory_order_acquire);
    };

    PSC_LOG_INFO("DMN-INST", "Connecting to FTP (127.0.0.1:" + std::to_string(spec.ftpPort) +
                             ") to install PSCD00002 (bin=" + std::to_string(binSize) +
                             "B, sfo=" + std::to_string(sfoSize) +
                             "B, prx=" + std::to_string(hasPlugin ? pluginSize : 0u) + "B)");

    const int ctrlFd = connectLoopback(spec.ftpPort, 5000, deadlineMs);
    if (ctrlFd < 0) {
        outMessage = spanish
            ? "Activa el servidor FTP en GoldHEN (Ajustes -> Enable FTP Server) y pulsa [X] otra vez."
            : "Enable GoldHEN FTP Server (GoldHEN Settings -> Enable FTP) and press [X] again.";
        PSC_LOG_WARN("DMN-INST", "127.0.0.1:" + std::to_string(spec.ftpPort) + " refused: " + outMessage);
        return false;
    }

    int code = 0;
    std::string reply;
    std::vector<StagedSwap> swaps;
    auto failBeforeSwap = [&](const std::string& err) {
        for (const auto& sw : swaps) {
            ftpDeleteBestEffort(ctrlFd, sw.tmpPath, deadlineMs);
        }
        (void)sendFtpCmd(ctrlFd, "QUIT", code, reply, deadlineMs);
        close(ctrlFd);
        outMessage = err;
        PSC_LOG_ERROR("DMN-INST", err);
        return false;
    };

    std::string loginErr;
    if (!ftpLogin(ctrlFd, deadlineMs, loginErr)) {
        return failBeforeSwap(loginErr);
    }

    if (spec.sendMtrw) {
        if (!sendFtpCmd(ctrlFd, "MTRW", code, reply, deadlineMs) || (code < 200 || code >= 300)) {
            PSC_LOG_WARN("DMN-INST", "MTRW returned code=" + std::to_string(code) + " (" + reply + "), continuing...");
        }
    }

    if (!sendFtpCmd(ctrlFd, "TYPE I", code, reply, deadlineMs) || code != 200) {
        return failBeforeSwap("FTP TYPE I rejected (" + std::to_string(code) + ")");
    }

    // Ensure target directories exist (ignore 550 if already created).
    if (!spec.remoteDaemonDir.empty()) {
        (void)sendFtpCmd(ctrlFd, "MKD " + spec.remoteDaemonDir, code, reply, deadlineMs);
    }
    const std::string sfoDir = parentDirOf(spec.remoteDaemonSfo);
    if (!sfoDir.empty() && sfoDir != spec.remoteDaemonDir) {
        (void)sendFtpCmd(ctrlFd, "MKD " + sfoDir, code, reply, deadlineMs);
    }

    StagedSwap binSwap;
    binSwap.target = spec.remoteDaemonBin;
    binSwap.tmpPath = spec.remoteDaemonBin + tmpSuffix;
    binSwap.bakPath = spec.remoteDaemonBin + ".psc_bak";
    binSwap.expectedSize = binSize;
    binSwap.isSelfBinary = isPs4SelfFile(spec.localDaemonBin.c_str());
    swaps.push_back(std::move(binSwap));
    swaps.push_back(StagedSwap{
        spec.remoteDaemonSfo, spec.remoteDaemonSfo + tmpSuffix, spec.remoteDaemonSfo + ".psc_bak", sfoSize
    });

    std::string upErr;
    if (!uploadFileViaFtp(ctrlFd, spec.localDaemonBin.c_str(), binSize, swaps[0].tmpPath, deadlineMs, swaps[0].expectedHash, upErr)) {
        return failBeforeSwap(upErr);
    }
    if (!uploadFileViaFtp(ctrlFd, spec.localDaemonSfo.c_str(), sfoSize, swaps[1].tmpPath, deadlineMs, swaps[1].expectedHash, upErr)) {
        return failBeforeSwap(upErr);
    }

    std::string mergedIni;
    bool updatePluginsIni = false;
    bool iniOriginFromBackupOnly = false;
    bool iniHadOrigin = false;
    size_t iniOriginSize = 0;
    uint64_t iniOriginHash = 0;
    if (hasPlugin) {
        const std::string pluginRoot = parentDirOf(spec.remotePluginDir);
        if (!pluginRoot.empty()) {
            (void)sendFtpCmd(ctrlFd, "MKD " + pluginRoot, code, reply, deadlineMs);
        }
        if (!spec.remotePluginDir.empty()) {
            (void)sendFtpCmd(ctrlFd, "MKD " + spec.remotePluginDir, code, reply, deadlineMs);
        }

        // Resolve plugins.ini origin from BOTH active file and recoverable backup BEFORE merging (FTP-1).
        const std::string iniBakPath = spec.remotePluginsIni + ".psc_bak";
        size_t iniSz = 0;
        size_t iniBakSz = 0;
        const RemoteProbeState iniState = ftpProbeRemote3(ctrlFd, spec.remotePluginsIni, iniSz, deadlineMs);
        if (iniState == RemoteProbeState::Indeterminate) {
            return failBeforeSwap(spanish
                ? "Estado ambiguo de plugins.ini; instalacion cancelada sin cambios."
                : "Indeterminate plugins.ini state; install aborted without mutation.");
        }
        const RemoteProbeState iniBakState = ftpProbeRemote3(ctrlFd, iniBakPath, iniBakSz, deadlineMs);
        if (iniBakState == RemoteProbeState::Indeterminate) {
            return failBeforeSwap(spanish
                ? "Estado ambiguo de plugins.ini.psc_bak; instalacion cancelada sin cambios."
                : "Indeterminate plugins.ini.psc_bak state; install aborted without mutation.");
        }

        std::string existingIni;
        if (iniState == RemoteProbeState::Present) {
            const FtpDownloadResult iniDl = downloadFileViaFtpStrict(
                ctrlFd, spec.remotePluginsIni, kMaxPluginsIniBytes, deadlineMs);
            if (iniDl.status != FtpDownloadStatus::Complete) {
                return failBeforeSwap(spanish
                    ? ("No se pudo leer plugins.ini de forma segura: " + iniDl.error)
                    : ("Could not safely read plugins.ini: " + iniDl.error));
            }
            existingIni = iniDl.data;
            iniHadOrigin = true;
            iniOriginSize = existingIni.size();
            iniOriginHash = fnv1aUpdate(fnv1aInit(), existingIni.data(), existingIni.size());
        } else if (iniBakState == RemoteProbeState::Present) {
            const FtpDownloadResult bakDl = downloadFileViaFtpStrict(
                ctrlFd, iniBakPath, kMaxPluginsIniBytes, deadlineMs);
            if (bakDl.status != FtpDownloadStatus::Complete) {
                return failBeforeSwap(spanish
                    ? ("No se pudo leer plugins.ini.psc_bak de forma segura: " + bakDl.error)
                    : ("Could not safely read plugins.ini.psc_bak: " + bakDl.error));
            }
            existingIni = bakDl.data;
            iniHadOrigin = true;
            iniOriginFromBackupOnly = true;
            iniOriginSize = existingIni.size();
            iniOriginHash = fnv1aUpdate(fnv1aInit(), existingIni.data(), existingIni.size());
        }

        mergedIni = mergeGoldHenPluginsIni(existingIni, spec.remotePluginBin);
        if (mergedIni.size() > kMaxPluginsIniBytes) {
            return failBeforeSwap(spanish
                ? "plugins.ini excederia el limite de 64 KiB; instalacion cancelada."
                : "Merged plugins.ini would exceed 64 KiB limit; install aborted.");
        }
        updatePluginsIni = (!iniHadOrigin) || (mergedIni != existingIni);

        StagedSwap prxSwap;
        prxSwap.target = spec.remotePluginBin;
        prxSwap.tmpPath = spec.remotePluginBin + tmpSuffix;
        prxSwap.bakPath = spec.remotePluginBin + ".psc_bak";
        prxSwap.expectedSize = pluginSize;
        prxSwap.isSelfBinary = isPs4SelfFile(spec.localPluginBin.c_str());
        swaps.push_back(std::move(prxSwap));
        if (!uploadFileViaFtp(ctrlFd, spec.localPluginBin.c_str(), pluginSize, swaps.back().tmpPath,
                              deadlineMs, swaps.back().expectedHash, upErr)) {
            return failBeforeSwap(upErr);
        }
        if (updatePluginsIni) {
            StagedSwap iniSwap;
            iniSwap.target = spec.remotePluginsIni;
            iniSwap.tmpPath = spec.remotePluginsIni + tmpSuffix;
            iniSwap.bakPath = iniBakPath;
            iniSwap.expectedSize = mergedIni.size();
            iniSwap.checkOriginHash = iniHadOrigin;
            iniSwap.checkOriginExistence = true;
            iniSwap.expectedInitialTargetExists = (iniState == RemoteProbeState::Present);
            iniSwap.expectedInitialBakExists = (iniBakState == RemoteProbeState::Present);
            iniSwap.originExpectedSize = iniOriginSize;
            iniSwap.originExpectedHash = iniOriginHash;
            iniSwap.verifyFinalHash = true;
            swaps.push_back(std::move(iniSwap));
            if (!uploadMemoryViaFtp(ctrlFd, mergedIni, swaps.back().tmpPath, deadlineMs, swaps.back().expectedHash, upErr)) {
                return failBeforeSwap(upErr);
            }
        }
    }

    // Verify every staged temp matches expected size BEFORE touching any target (FTP-1).
    // GoldHEN FTP v2.2 auto-decrypts PS4 SELF files on SIZE, reporting the larger ELF size.
    for (const auto& sw : swaps) {
        size_t tmpSz = 0;
        const RemoteProbeState tmpState = ftpProbeRemote3(ctrlFd, sw.tmpPath, tmpSz, deadlineMs);
        const bool sizeOk = sw.isSelfBinary
            ? (tmpSz >= std::max<size_t>(1024u, sw.expectedSize / 2u))
            : (tmpSz == sw.expectedSize);
        if (tmpState != RemoteProbeState::Present || !sizeOk) {
            return failBeforeSwap("Staged temp verification failed for " + sw.tmpPath +
                                  " (got=" + std::to_string(tmpSz) +
                                  ", expected=" + std::to_string(sw.expectedSize) +
                                  ", self=" + (sw.isSelfBinary ? "1" : "0") + ")");
        }
    }

    if (isCancelled()) {
        return failBeforeSwap(spanish ? "Instalacion cancelada antes de promover." : "Install cancelled before promote.");
    }

    // COMPLETE read-only inventory across ALL swaps BEFORE the first mutation (FTP-1).
    for (auto& sw : swaps) {
        size_t origSz = 0;
        const RemoteProbeState tState = ftpProbeRemote3(ctrlFd, sw.target, origSz, deadlineMs);
        if (tState == RemoteProbeState::Indeterminate) {
            return failBeforeSwap("Indeterminate target state for " + sw.target + "; aborted before mutation");
        }
        size_t bakSz = 0;
        const RemoteProbeState bState = ftpProbeRemote3(ctrlFd, sw.bakPath, bakSz, deadlineMs);
        if (bState == RemoteProbeState::Indeterminate) {
            return failBeforeSwap("Indeterminate backup state for " + sw.bakPath + "; aborted before mutation");
        }
        sw.hadOriginal = (tState == RemoteProbeState::Present);
        sw.origSize = origSz;
        sw.hadPreExistingBak = (bState == RemoteProbeState::Present);
        sw.preBakSize = bakSz;
    }

    auto verifyRemoteFileHash = [&](const std::string& path,
                                    size_t expectedSz,
                                    uint64_t expectedH) -> bool {
        if (expectedSz > kMaxPluginsIniBytes) {
            return false;
        }
        const FtpDownloadResult dl = downloadFileViaFtpStrict(ctrlFd, path, kMaxPluginsIniBytes, deadlineMs);
        if (dl.status != FtpDownloadStatus::Complete || dl.data.size() != expectedSz) {
            return false;
        }
        const uint64_t h = fnv1aUpdate(fnv1aInit(), dl.data.data(), dl.data.size());
        return h == expectedH;
    };

    // Verify plugins.ini existence & origin have NOT changed between initial read and swap (FTP-1).
    for (const auto& sw : swaps) {
        if (sw.checkOriginExistence &&
            (sw.hadOriginal != sw.expectedInitialTargetExists ||
             sw.hadPreExistingBak != sw.expectedInitialBakExists)) {
            return failBeforeSwap("Origin existence changed before promote for " + sw.target);
        }
        if (!sw.checkOriginHash) {
            continue;
        }
        if (sw.hadOriginal) {
            if (!verifyRemoteFileHash(sw.target, sw.originExpectedSize, sw.originExpectedHash)) {
                return failBeforeSwap("Origin file changed before promote for " + sw.target);
            }
        } else if (sw.hadPreExistingBak) {
            if (!verifyRemoteFileHash(sw.bakPath, sw.originExpectedSize, sw.originExpectedHash)) {
                return failBeforeSwap("Origin backup changed before promote for " + sw.bakPath);
            }
        }
    }

    // If a prior interrupted install left a backup without a target, restore it BEFORE mutating any other file.
    for (auto& sw : swaps) {
        if (!sw.hadOriginal && sw.hadPreExistingBak) {
            if (ftpRenameDetailed(ctrlFd, sw.bakPath, sw.target, deadlineMs) != FtpRenameOutcome::Success) {
                return failBeforeSwap("Existing backup could not be restored for " + sw.target);
            }
            sw.hadOriginal = true;
            sw.origSize = sw.preBakSize;
            sw.hadPreExistingBak = false;
        }
    }
    if (hasPlugin && iniOriginFromBackupOnly && !updatePluginsIni) {
        // Backup already contained our plugin entry while active plugins.ini was missing:
        // verify active plugins.ini was NOT created concurrently before restoring backup.
        size_t activeIniSz = 0;
        if (ftpProbeRemote3(ctrlFd, spec.remotePluginsIni, activeIniSz, deadlineMs) != RemoteProbeState::MissingConfirmed) {
            return failBeforeSwap("Active plugins.ini appeared or became ambiguous before backup restore");
        }
        const std::string iniBakPath = spec.remotePluginsIni + ".psc_bak";
        if (!verifyRemoteFileHash(iniBakPath, iniOriginSize, iniOriginHash)) {
            return failBeforeSwap("plugins.ini.psc_bak changed before restore");
        }
        if (ftpRenameDetailed(ctrlFd, iniBakPath, spec.remotePluginsIni, deadlineMs) != FtpRenameOutcome::Success) {
            return failBeforeSwap("Could not restore plugins.ini.psc_bak to plugins.ini");
        }
    }

    if (isCancelled()) {
        return failBeforeSwap(spanish ? "Instalacion cancelada antes de promover." : "Install cancelled before promote.");
    }

    // Checked backup + promote + verifying rollback on any failure (FTP-1 / FTP-2).
    bool swapFailed = false;
    std::string swapErr;
    for (auto& sw : swaps) {
        if (sw.hadOriginal) {
            if (sw.hadPreExistingBak) {
                if (!ftpDeleteChecked(ctrlFd, sw.bakPath, deadlineMs)) {
                    swapFailed = true;
                    swapErr = "Could not clear stale backup for " + sw.target;
                    break;
                }
                sw.hadPreExistingBak = false;
            }
            const FtpRenameOutcome bakOut = ftpRenameDetailed(ctrlFd, sw.target, sw.bakPath, deadlineMs);
            if (bakOut != FtpRenameOutcome::Success) {
                if (bakOut == FtpRenameOutcome::UncertainIo) {
                    sw.bakUncertain = true;
                }
                swapFailed = true;
                swapErr = "Backup rename failed/uncertain for " + sw.target;
                break;
            }
            sw.movedToBak = true;
        }
        const FtpRenameOutcome promOut = ftpRenameDetailed(ctrlFd, sw.tmpPath, sw.target, deadlineMs);
        if (promOut != FtpRenameOutcome::Success) {
            if (promOut == FtpRenameOutcome::UncertainIo) {
                sw.promoteUncertain = true;
            } else {
                sw.promoteRejected = true;
            }
            swapFailed = true;
            swapErr = "Promote rename failed/uncertain for " + sw.target;
            break;
        }
        sw.promoted = true;
    }

    // Verify promoted hash-tracked files (plugins.ini) BEFORE deleting any backup (FTP-1).
    if (!swapFailed) {
        for (const auto& sw : swaps) {
            if (sw.verifyFinalHash && !verifyRemoteFileHash(sw.target, sw.expectedSize, sw.expectedHash)) {
                swapFailed = true;
                swapErr = "Final content verification failed for " + sw.target;
                break;
            }
        }
    }

    if (swapFailed) {
        const int64_t rbDeadline = nowMonotonicMs() + static_cast<int64_t>(std::max(2, spec.rollbackTimeoutSec)) * 1000LL;
        int rbFd = ctrlFd;
        bool rbReconnected = false;
        auto probeOrReconnect3 = [&](const std::string& p, size_t& sz) -> RemoteProbeState {
            RemoteProbeState st = ftpProbeRemote3(rbFd, p, sz, rbDeadline);
            if (st != RemoteProbeState::Indeterminate) {
                return st;
            }
            if (!rbReconnected && !deadlineExceeded(rbDeadline)) {
                rbReconnected = true;
                const int newFd = connectLoopback(spec.ftpPort, 3000, rbDeadline);
                if (newFd >= 0) {
                    std::string rbLoginErr;
                    if (ftpLogin(newFd, rbDeadline, rbLoginErr)) {
                        int rc = 0;
                        std::string rr;
                        if (spec.sendMtrw) {
                            (void)sendFtpCmd(newFd, "MTRW", rc, rr, rbDeadline);
                        }
                        (void)sendFtpCmd(newFd, "TYPE I", rc, rr, rbDeadline);
                        close(rbFd);
                        rbFd = newFd;
                        return ftpProbeRemote3(rbFd, p, sz, rbDeadline);
                    }
                    close(newFd);
                }
            }
            return RemoteProbeState::Indeterminate;
        };

        auto matchesStagedContent = [&](const StagedSwap& sw, size_t remoteSz) -> bool {
            if (remoteSz != sw.expectedSize) {
                return false;
            }
            if (remoteSz > 64u * 1024u) {
                return false;
            }
            const FtpDownloadResult dl = downloadFileViaFtpStrict(rbFd, sw.target, 64u * 1024u, rbDeadline);
            if (dl.status != FtpDownloadStatus::Complete || dl.data.size() != sw.expectedSize) {
                return false;
            }
            const uint64_t h = fnv1aUpdate(fnv1aInit(), dl.data.data(), dl.data.size());
            return h == sw.expectedHash;
        };

        bool allVerified = true;
        for (size_t i = swaps.size(); i > 0; --i) {
            auto& sw = swaps[i - 1];
            size_t targetSz = 0;
            size_t bakSz = 0;
            const RemoteProbeState tState = probeOrReconnect3(sw.target, targetSz);
            const RemoteProbeState bState = probeOrReconnect3(sw.bakPath, bakSz);
            if (tState == RemoteProbeState::Indeterminate || bState == RemoteProbeState::Indeterminate) {
                allVerified = false;
                continue;
            }
            if (sw.hadOriginal) {
                if (bState == RemoteProbeState::Present) {
                    if (tState == RemoteProbeState::Present) {
                        // Backup is confirmed safe; only delete target if we actually promoted/uncertain-moved.
                        if (sw.promoted || sw.promoteUncertain || sw.bakUncertain) {
                            if (!ftpDeleteChecked(rbFd, sw.target, rbDeadline)) {
                                allVerified = false;
                                continue;
                            }
                        } else {
                            // Never deleted original when promote was never attempted.
                            allVerified = false;
                            continue;
                        }
                    }
                    if (ftpRenameDetailed(rbFd, sw.bakPath, sw.target, rbDeadline) == FtpRenameOutcome::Success) {
                        sw.restoredFromBak = true;
                    } else {
                        allVerified = false;
                    }
                } else {
                    // Backup confirmed absent: NEVER delete target!
                    // If the original was moved (or possibly moved) without confirmed restoration, rollback is INCOMPLETE.
                    if (sw.movedToBak || sw.promoted || sw.bakUncertain || sw.promoteUncertain) {
                        allVerified = false;
                    } else if (tState != RemoteProbeState::Present) {
                        allVerified = false;
                    }
                }
            } else {
                // Target had no original before this transaction.
                if (sw.promoteRejected) {
                    // Promote was explicitly rejected; do NOT delete whatever occupies target.
                } else if (tState == RemoteProbeState::Present &&
                           (sw.promoted || (sw.promoteUncertain && matchesStagedContent(sw, targetSz)))) {
                    if (!ftpDeleteChecked(rbFd, sw.target, rbDeadline)) {
                        allVerified = false;
                    }
                } else if (sw.promoteUncertain && tState == RemoteProbeState::Present) {
                    // Cannot prove target came from us: do NOT delete it and mark rollback unverified.
                    allVerified = false;
                }
            }
            ftpDeleteBestEffort(rbFd, sw.tmpPath, rbDeadline);
        }

        // Final verification pass over EVERY swap target and backup (FTP-1).
        for (const auto& sw : swaps) {
            size_t tSz = 0;
            size_t bSz = 0;
            const RemoteProbeState tState = probeOrReconnect3(sw.target, tSz);
            const RemoteProbeState bState = probeOrReconnect3(sw.bakPath, bSz);
            if (sw.hadOriginal) {
                if ((sw.movedToBak || sw.promoted || sw.bakUncertain || sw.promoteUncertain) &&
                    !sw.restoredFromBak) {
                    allVerified = false;
                } else if (tState != RemoteProbeState::Present || bState != RemoteProbeState::MissingConfirmed) {
                    allVerified = false;
                } else if (sw.origSize > 0 && tSz != sw.origSize) {
                    allVerified = false;
                }
            } else {
                if (tState != RemoteProbeState::MissingConfirmed) {
                    allVerified = false;
                }
            }
        }

        (void)sendFtpCmd(rbFd, "QUIT", code, reply, rbDeadline);
        close(rbFd);
        outMessage = allVerified
            ? (swapErr + " (rollback verified)")
            : (swapErr + " (rollback INCOMPLETE — reinstall required)");
        PSC_LOG_ERROR("DMN-INST", allVerified
            ? ("Rolled back install verified after error: " + swapErr)
            : ("Rollback incomplete — reinstall required: " + swapErr));
        return false;
    }

    if (spec.sendChmod) {
        (void)sendFtpCmd(ctrlFd, "SITE CHMOD 755 " + spec.remoteDaemonBin, code, reply, deadlineMs);
        if (hasPlugin) {
            (void)sendFtpCmd(ctrlFd, "SITE CHMOD 755 " + spec.remotePluginBin, code, reply, deadlineMs);
        }
    }
    for (const auto& sw : swaps) {
        if (sw.movedToBak) {
            ftpDeleteBestEffort(ctrlFd, sw.bakPath, deadlineMs);
        }
    }
    (void)sendFtpCmd(ctrlFd, "QUIT", code, reply, deadlineMs);
    close(ctrlFd);

    // Persist a sandbox-visible verified receipt with VERSION= (UPD-2).
    if (!spec.markerPath.empty()) {
        const std::string markerDir = parentDirOf(spec.markerPath);
        if (!markerDir.empty()) {
            mkdir(markerDir.c_str(), 0777);
        }
        std::ofstream marker(spec.markerPath, std::ios::trunc);
        if (marker.is_open()) {
            if (!spec.versionTag.empty()) {
                marker << "VERSION=" << spec.versionTag << "\n";
            }
            if (!spec.instanceId.empty()) {
                marker << "INSTANCE=" << spec.instanceId << "\n";
            }
            marker << "PSCD00002=" << binSize << "\n";
            if (hasPlugin) {
                marker << "PRX=" << pluginSize << "\n";
            }
        }
    }

    PSC_LOG_INFO("DMN-INST", "PSCD00002" + std::string(hasPlugin ? " + pscordia_audio.prx" : "") + " installed successfully");
    outMessage = hasPlugin
        ? (spanish
            ? "Daemon PSCD00002 + Plugin Audio In-Game instalados! Activa 'Enable Plugins Loader' en GoldHEN y reinicia la PS4."
            : "Daemon PSCD00002 + In-Game Audio Plugin installed! Enable 'Plugins Loader' in GoldHEN and reboot PS4.")
        : (spanish
            ? "Daemon PSCD00002 instalado! Reinicia la PS4 una vez para activar voz en segundo plano."
            : "Daemon PSCD00002 installed! Reboot your PS4 once to enable background voice while gaming.");
    return true;
}

bool installBundledDaemonViaGoldHenFtp(std::string& outMessage,
                                       bool spanish,
                                       const std::atomic<bool>* cancelFlag,
                                       const std::string& installedOnInstanceId) {
    size_t binSize = 0;
    size_t sfoSize = 0;
    if (!fileSizeOk(kBundledDaemonBin, 16u * 1024u, binSize) ||
        !fileSizeOk(kBundledDaemonSfo, 64u, sfoSize)) {
        outMessage = spanish
            ? "Este PKG no incluye los archivos del daemon (/app0/assets/daemon)."
            : "Bundled daemon files missing in /app0/assets/daemon.";
        PSC_LOG_ERROR("DMN-INST", outMessage);
        return false;
    }

    DaemonInstallSpec spec;
    spec.ftpPort = 2121;
    spec.localDaemonBin = kBundledDaemonBin;
    spec.localDaemonSfo = kBundledDaemonSfo;
    size_t pluginSize = 0;
    if (fileSizeOk(kBundledPluginBin, 1024u, pluginSize)) {
        spec.localPluginBin = kBundledPluginBin;
    }
    spec.remoteDaemonDir = "/system/vsh/app/PSCD00002";
    spec.remoteDaemonBin = "/system/vsh/app/PSCD00002/eboot.bin";
    spec.remoteDaemonSfo = "/system/vsh/app/PSCD00002/sce_sys/param.sfo";
    spec.remotePluginDir = "/data/GoldHEN/plugins";
    spec.remotePluginBin = kInstalledAudioPluginPath;
    spec.remotePluginsIni = kRemotePluginsIni;
    spec.markerPath = kDaemonInstalledMarkerPath;
    spec.versionTag = kDaemonBuildVersion;
    spec.instanceId = installedOnInstanceId;
    spec.sendMtrw = true;
    spec.sendChmod = true;
    spec.totalTimeoutSec = 90;
    spec.rollbackTimeoutSec = 10;

    return installDaemonViaFtpCustom(spec, outMessage, spanish, cancelFlag);
}

bool probeDaemonInstalledViaGoldHenFtp(const char* titleId) {
    if (!titleId || !*titleId) {
        return false;
    }
    const int64_t deadlineMs = nowMonotonicMs() + 3000LL;
    const int ctrlFd = connectLoopback(2121, 1500, deadlineMs);
    if (ctrlFd < 0) {
        return false;
    }
    std::string loginErr;
    if (!ftpLogin(ctrlFd, deadlineMs, loginErr)) {
        close(ctrlFd);
        return false;
    }
    int code = 0;
    std::string reply;
    size_t sz = 0;
    const std::string target = std::string("/system/vsh/app/") + titleId + "/eboot.bin";
    const RemoteProbeState st = ftpProbeRemote3(ctrlFd, target, sz, deadlineMs);
    (void)sendFtpCmd(ctrlFd, "QUIT", code, reply, deadlineMs);
    close(ctrlFd);
    return (st == RemoteProbeState::Present && sz > 16u * 1024u);
}

}  // namespace pscordia
