#include "pscordia/platform/ps4_daemon_installer.hpp"
#include "pscordia/core/logger.hpp"

#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

bool fileSizeOk(const char* path, size_t minBytes, size_t& outSize) {
    struct stat st {};
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    outSize = static_cast<size_t>(st.st_size);
    return outSize >= minBytes;
}

int connectLoopback(uint16_t port, int timeoutSec) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    timeval tv { timeoutSec, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
#endif

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool deadlineExceeded(int64_t deadlineMs) {
    return deadlineMs > 0 && nowMonotonicMs() >= deadlineMs;
}

bool sendAll(int fd, const char* data, size_t len, int64_t deadlineMs) {
    size_t sent = 0;
    while (sent < len) {
        if (deadlineExceeded(deadlineMs)) {
            return false;
        }
        const ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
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
            if (deadlineExceeded(deadlineMs)) {
                return false;
            }
            const ssize_t n = recv(ctrlFd, &ch, 1, 0);
            if (n < 0 && errno == EINTR) {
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

bool uploadFileViaFtp(int ctrlFd,
                      const char* localPath,
                      size_t expectedLocalSize,
                      const std::string& remotePath,
                      int64_t deadlineMs,
                      std::string& outErr) {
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

    const int dataFd = connectLoopback(dataPort, 8);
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
    size_t totalSent = 0;
    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            if (!sendAll(dataFd, buf.data(), static_cast<size_t>(got), deadlineMs)) {
                writeOk = false;
                break;
            }
            totalSent += static_cast<size_t>(got);
        }
    }
    const bool readOk = !in.bad() && in.eof() && (totalSent == expectedLocalSize);

    shutdown(dataFd, SHUT_WR);
    close(dataFd);

    if (!readFtpReply(ctrlFd, code, reply, deadlineMs) || !writeOk || !readOk || (code != 226 && code != 250)) {
        outErr = "FTP upload incomplete for " + remotePath + " (" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

bool uploadMemoryViaFtp(int ctrlFd,
                        const std::string& data,
                        const std::string& remotePath,
                        int64_t deadlineMs,
                        std::string& outErr) {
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
    const int dataFd = connectLoopback(dataPort, 8);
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
    const int dataFd = connectLoopback(dataPort, 5);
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
        if (deadlineExceeded(deadlineMs)) {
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
        if (errno == EINTR) {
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

bool ftpRenameChecked(int ctrlFd, const std::string& from, const std::string& to, int64_t deadlineMs) {
    int code = 0;
    std::string reply;
    if (!sendFtpCmd(ctrlFd, "RNFR " + from, code, reply, deadlineMs) || code != 350) {
        return false;
    }
    return sendFtpCmd(ctrlFd, "RNTO " + to, code, reply, deadlineMs) && code == 250;
}

void ftpDeleteBestEffort(int ctrlFd, const std::string& path, int64_t deadlineMs) {
    int code = 0;
    std::string reply;
    (void)sendFtpCmd(ctrlFd, "DELE " + path, code, reply, deadlineMs);
}

bool ftpProbeRemote(int ctrlFd,
                    const std::string& remotePath,
                    bool& outExists,
                    size_t& outSize,
                    int64_t deadlineMs) {
    outExists = false;
    outSize = 0;
    int code = 0;
    std::string reply;
    const bool ok = ftpQuerySize(ctrlFd, remotePath, outExists, outSize, code, reply, deadlineMs);
    if (ok && code == 213) {
        return true;
    }
    if (code == 550) {
        outExists = false;
        outSize = 0;
        return true;
    }
    return false;
}

struct StagedSwap {
    std::string target;
    std::string tmpPath;
    std::string bakPath;
    size_t expectedSize = 0;
    bool hadOriginal = false;
    bool movedToBak = false;
    bool bakUncertain = false;
    bool promoted = false;
    bool promoteUncertain = false;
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

FtpDownloadResult ftpDownloadFromLoopback(uint16_t port,
                                          const std::string& remotePath,
                                          size_t maxBytes,
                                          int totalTimeoutSec) {
    FtpDownloadResult res;
    const int64_t deadlineMs = nowMonotonicMs() + static_cast<int64_t>(totalTimeoutSec) * 1000LL;
    const int ctrlFd = connectLoopback(port, 5);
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

bool installBundledDaemonViaGoldHenFtp(std::string& outMessage, bool spanish) {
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

    size_t pluginSize = 0;
    const bool hasPlugin = fileSizeOk(kBundledPluginBin, 1024u, pluginSize);
    const int64_t deadlineMs = nowMonotonicMs() + 45000LL;

    PSC_LOG_INFO("DMN-INST", "Connecting to GoldHEN FTP (127.0.0.1:2121) to install PSCD00002 (bin=" +
                             std::to_string(binSize) + "B, sfo=" + std::to_string(sfoSize) +
                             "B, prx=" + std::to_string(hasPlugin ? pluginSize : 0u) + "B)");

    const int ctrlFd = connectLoopback(2121, 5);
    if (ctrlFd < 0) {
        outMessage = spanish
            ? "Activa el servidor FTP en GoldHEN (Ajustes -> Enable FTP Server) y pulsa [X] otra vez."
            : "Enable GoldHEN FTP Server (GoldHEN Settings -> Enable FTP) and press [X] again.";
        PSC_LOG_WARN("DMN-INST", "127.0.0.1:2121 refused: " + outMessage);
        return false;
    }

    int code = 0;
    std::string reply;
    std::vector<StagedSwap> swaps;
    auto fail = [&](const std::string& err) {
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
        return fail(loginErr);
    }

    // Mount /system read-write via GoldHEN's built-in MTRW command (firmware-agnostic).
    if (!sendFtpCmd(ctrlFd, "MTRW", code, reply, deadlineMs) || (code < 200 || code >= 300)) {
        PSC_LOG_WARN("DMN-INST", "MTRW returned code=" + std::to_string(code) + " (" + reply + "), continuing...");
    }

    if (!sendFtpCmd(ctrlFd, "TYPE I", code, reply, deadlineMs) || code != 200) {
        return fail("FTP TYPE I rejected (" + std::to_string(code) + ")");
    }

    // Ensure target directories exist (ignore 550 if already created).
    (void)sendFtpCmd(ctrlFd, "MKD /system/vsh/app/PSCD00002", code, reply, deadlineMs);
    (void)sendFtpCmd(ctrlFd, "MKD /system/vsh/app/PSCD00002/sce_sys", code, reply, deadlineMs);

    // Stage daemon files into .psc_tmp first (FTP-2).
    const std::string daemonBinTarget = "/system/vsh/app/PSCD00002/eboot.bin";
    const std::string daemonSfoTarget = "/system/vsh/app/PSCD00002/sce_sys/param.sfo";
    swaps.push_back(StagedSwap{daemonBinTarget, daemonBinTarget + ".psc_tmp", daemonBinTarget + ".psc_bak", binSize});
    swaps.push_back(StagedSwap{daemonSfoTarget, daemonSfoTarget + ".psc_tmp", daemonSfoTarget + ".psc_bak", sfoSize});

    std::string upErr;
    if (!uploadFileViaFtp(ctrlFd, kBundledDaemonBin, binSize, swaps[0].tmpPath, deadlineMs, upErr)) {
        return fail(upErr);
    }
    if (!uploadFileViaFtp(ctrlFd, kBundledDaemonSfo, sfoSize, swaps[1].tmpPath, deadlineMs, upErr)) {
        return fail(upErr);
    }

    std::string mergedIni;
    bool updatePluginsIni = false;
    if (hasPlugin) {
        (void)sendFtpCmd(ctrlFd, "MKD /data/GoldHEN", code, reply, deadlineMs);
        (void)sendFtpCmd(ctrlFd, "MKD /data/GoldHEN/plugins", code, reply, deadlineMs);

        // Strictly read existing plugins.ini BEFORE touching any file (FTP-1 / FTP-3).
        const FtpDownloadResult iniDl = downloadFileViaFtpStrict(
            ctrlFd, kRemotePluginsIni, kMaxPluginsIniBytes, deadlineMs);
        if (iniDl.status == FtpDownloadStatus::Error) {
            return fail(spanish
                ? ("No se pudo leer plugins.ini de forma segura: " + iniDl.error)
                : ("Could not safely read plugins.ini: " + iniDl.error));
        }
        const std::string existingIni =
            (iniDl.status == FtpDownloadStatus::Complete) ? iniDl.data : "";
        mergedIni = mergeGoldHenPluginsIni(existingIni, kInstalledAudioPluginPath);
        if (mergedIni.size() > kMaxPluginsIniBytes) {
            return fail(spanish
                ? "plugins.ini excederia el limite de 64 KiB; instalacion cancelada."
                : "Merged plugins.ini would exceed 64 KiB limit; install aborted.");
        }
        updatePluginsIni = (iniDl.status == FtpDownloadStatus::MissingConfirmed) || (mergedIni != existingIni);

        const std::string prxTarget = kInstalledAudioPluginPath;
        swaps.push_back(StagedSwap{prxTarget, prxTarget + ".psc_tmp", prxTarget + ".psc_bak", pluginSize});
        if (!uploadFileViaFtp(ctrlFd, kBundledPluginBin, pluginSize, swaps.back().tmpPath, deadlineMs, upErr)) {
            return fail(upErr);
        }
        if (updatePluginsIni) {
            const std::string iniTarget = kRemotePluginsIni;
            swaps.push_back(StagedSwap{iniTarget, iniTarget + ".psc_tmp", iniTarget + ".psc_bak", mergedIni.size()});
            if (!uploadMemoryViaFtp(ctrlFd, mergedIni, swaps.back().tmpPath, deadlineMs, upErr)) {
                return fail(upErr);
            }
        }
    }

    // Verify every staged .psc_tmp matches expected size BEFORE touching any target (FTP-1).
    for (const auto& sw : swaps) {
        bool tmpExists = false;
        size_t tmpSz = 0;
        if (!ftpProbeRemote(ctrlFd, sw.tmpPath, tmpExists, tmpSz, deadlineMs) ||
            !tmpExists || tmpSz != sw.expectedSize) {
            return fail("Staged temp verification failed for " + sw.tmpPath);
        }
    }

    // Checked backup + promote + reconciling rollback on indeterminate/failed state (FTP-1 / FTP-2).
    bool swapFailed = false;
    std::string swapErr;
    for (auto& sw : swaps) {
        bool hasOrig = false;
        size_t origSz = 0;
        if (!ftpProbeRemote(ctrlFd, sw.target, hasOrig, origSz, deadlineMs)) {
            swapFailed = true;
            swapErr = "Indeterminate target state for " + sw.target;
            break;
        }
        bool hasBak = false;
        size_t bakSz = 0;
        if (!ftpProbeRemote(ctrlFd, sw.bakPath, hasBak, bakSz, deadlineMs)) {
            swapFailed = true;
            swapErr = "Indeterminate backup state for " + sw.bakPath;
            break;
        }
        if (!hasOrig && hasBak) {
            // Prior install may have been interrupted mid-swap: preserve and restore backup first.
            if (!ftpRenameChecked(ctrlFd, sw.bakPath, sw.target, deadlineMs)) {
                swapFailed = true;
                swapErr = "Existing backup could not be restored for " + sw.target;
                break;
            }
            hasOrig = true;
            hasBak = false;
        }
        if (hasOrig) {
            sw.hadOriginal = true;
            if (hasBak) {
                ftpDeleteBestEffort(ctrlFd, sw.bakPath, deadlineMs);
            }
            if (!ftpRenameChecked(ctrlFd, sw.target, sw.bakPath, deadlineMs)) {
                sw.bakUncertain = true;
                swapFailed = true;
                swapErr = "Backup rename failed/uncertain for " + sw.target;
                break;
            }
            sw.movedToBak = true;
        }
        if (!ftpRenameChecked(ctrlFd, sw.tmpPath, sw.target, deadlineMs)) {
            sw.promoteUncertain = true;
            swapFailed = true;
            swapErr = "Promote rename failed/uncertain for " + sw.target;
            break;
        }
        sw.promoted = true;
    }

    if (swapFailed) {
        const int64_t rbDeadline = nowMonotonicMs() + 10000LL;
        int rbFd = ctrlFd;
        bool rbReconnected = false;
        auto probeOrReconnect = [&](const std::string& p, bool& exists, size_t& sz) -> bool {
            if (ftpProbeRemote(rbFd, p, exists, sz, rbDeadline)) {
                return true;
            }
            if (!rbReconnected) {
                rbReconnected = true;
                const int newFd = connectLoopback(2121, 5);
                if (newFd >= 0) {
                    std::string rbLoginErr;
                    if (ftpLogin(newFd, rbDeadline, rbLoginErr)) {
                        int rc = 0;
                        std::string rr;
                        (void)sendFtpCmd(newFd, "MTRW", rc, rr, rbDeadline);
                        (void)sendFtpCmd(newFd, "TYPE I", rc, rr, rbDeadline);
                        close(rbFd);
                        rbFd = newFd;
                        return ftpProbeRemote(rbFd, p, exists, sz, rbDeadline);
                    }
                    close(newFd);
                }
            }
            return false;
        };

        bool allVerified = true;
        for (size_t i = swaps.size(); i > 0; --i) {
            const auto& sw = swaps[i - 1];
            bool targetExists = false;
            size_t targetSz = 0;
            bool bakExists = false;
            size_t bakSz = 0;
            const bool tOk = probeOrReconnect(sw.target, targetExists, targetSz);
            const bool bOk = probeOrReconnect(sw.bakPath, bakExists, bakSz);
            if (!tOk || !bOk) {
                allVerified = false;
                continue;
            }
            if (bakExists && (sw.promoted || sw.promoteUncertain || !targetExists || sw.bakUncertain)) {
                if (targetExists && (sw.promoted || sw.promoteUncertain)) {
                    ftpDeleteBestEffort(rbFd, sw.target, rbDeadline);
                }
                if (!ftpRenameChecked(rbFd, sw.bakPath, sw.target, rbDeadline)) {
                    allVerified = false;
                }
            } else if ((sw.promoted || sw.promoteUncertain) && !sw.hadOriginal && targetExists) {
                ftpDeleteBestEffort(rbFd, sw.target, rbDeadline);
            }
            ftpDeleteBestEffort(rbFd, sw.tmpPath, rbDeadline);
        }

        for (const auto& sw : swaps) {
            if (sw.hadOriginal) {
                bool exists = false;
                size_t sz = 0;
                if (!probeOrReconnect(sw.target, exists, sz) || !exists) {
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

    (void)sendFtpCmd(ctrlFd, "SITE CHMOD 755 " + daemonBinTarget, code, reply, deadlineMs);
    if (hasPlugin) {
        (void)sendFtpCmd(ctrlFd, std::string("SITE CHMOD 755 ") + kInstalledAudioPluginPath, code, reply, deadlineMs);
    }
    for (const auto& sw : swaps) {
        if (sw.movedToBak) {
            ftpDeleteBestEffort(ctrlFd, sw.bakPath, deadlineMs);
        }
    }
    (void)sendFtpCmd(ctrlFd, "QUIT", code, reply, deadlineMs);
    close(ctrlFd);

    // Persist a sandbox-visible marker in /data/pscordia/.
    mkdir("/data/pscordia", 0777);
    {
        std::ofstream marker(kDaemonInstalledMarkerPath, std::ios::trunc);
        if (marker.is_open()) {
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

bool probeDaemonInstalledViaGoldHenFtp(const char* titleId) {
    if (!titleId || !*titleId) {
        return false;
    }
    const int64_t deadlineMs = nowMonotonicMs() + 3000LL;
    const int ctrlFd = connectLoopback(2121, 1);
    if (ctrlFd < 0) {
        return false;
    }

    bool found = false;
    std::string loginErr;
    if (ftpLogin(ctrlFd, deadlineMs, loginErr)) {
        const std::string remoteBin = std::string("/system/vsh/app/") + titleId + "/eboot.bin";
        bool hasSize = false;
        size_t sz = 0;
        int sc = 0;
        std::string sr;
        if (ftpQuerySize(ctrlFd, remoteBin, hasSize, sz, sc, sr, deadlineMs) && hasSize && sz > 16384u) {
            found = true;
        }
        int qc = 0;
        std::string qr;
        (void)sendFtpCmd(ctrlFd, "QUIT", qc, qr, deadlineMs);
    }
    close(ctrlFd);

    if (found) {
        mkdir("/data/pscordia", 0777);
        std::ofstream marker(kDaemonInstalledMarkerPath, std::ios::trunc);
        if (marker.is_open()) {
            marker << titleId << "=ftp_verified\n";
        }
        PSC_LOG_INFO("DMN-INST", std::string("Verified ") + titleId + " via local GoldHEN FTP; wrote marker");
    }
    return found;
}

}  // namespace pscordia
