#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pscordia {

enum class FtpDownloadStatus {
    Complete,
    MissingConfirmed,
    Error
};

struct FtpDownloadResult {
    FtpDownloadStatus status = FtpDownloadStatus::Error;
    std::string data;
    std::string error;
};

struct DaemonInstallSpec {
    uint16_t ftpPort = 2121;
    std::string localDaemonBin;
    std::string localDaemonSfo;
    std::string localPluginBin;
    std::string remoteDaemonDir;
    std::string remoteDaemonBin;
    std::string remoteDaemonSfo;
    std::string remotePluginDir;
    std::string remotePluginBin;
    std::string remotePluginsIni;
    std::string markerPath;
    std::string versionTag;
    std::string instanceId;
    bool sendMtrw = true;
    bool sendChmod = true;
    int totalTimeoutSec = 45;
    int rollbackTimeoutSec = 10;
};

struct DaemonInstallReceipt {
    std::string version;
    std::string instanceId;
};

/**
 * Installs or updates the bundled background daemon (PSCD00002) from
 * /app0/assets/daemon/{eboot.bin, param.sfo} to /system/vsh/app/PSCD00002/
 * and the GoldHEN in-game audio bridge plugin (pscordia_audio.prx) to
 * /data/GoldHEN/plugins/ using staged temp files, full read-only inventory,
 * checked swap, and verifying rollback.
 *
 * Firmware-agnostic (works on 5.05 through 12.52+/14.04) and strictly opt-in.
 */
bool installBundledDaemonViaGoldHenFtp(std::string& outMessage,
                                       bool spanish,
                                       const std::atomic<bool>* cancelFlag = nullptr,
                                       const std::string& installedOnInstanceId = "");

/**
 * Parameterized transactional FTP installer used by both PS4 runtime and
 * host fault-injection regression tests (FTP-1 / UPD-2).
 */
bool installDaemonViaFtpCustom(const DaemonInstallSpec& spec,
                               std::string& outMessage,
                               bool spanish,
                               const std::atomic<bool>* cancelFlag = nullptr);

/**
 * Fast loopback probe against GoldHEN FTP (127.0.0.1:2121) to check whether
 * /system/vsh/app/<titleId>/eboot.bin exists outside the PS4 app sandbox.
 */
bool probeDaemonInstalledViaGoldHenFtp(const char* titleId);

/**
 * Safely merges a plugin path into GoldHEN's plugins.ini under [default],
 * preserving UTF-8 BOM, original line endings (CRLF/LF), existing sections,
 * comments, and entries without duplicating.
 */
std::string mergeGoldHenPluginsIni(const std::string& existingIni, const std::string& pluginPath);

/**
 * Reads the verified VERSION= and INSTANCE= receipt written by a successful daemon install.
 */
DaemonInstallReceipt readInstalledDaemonReceipt(const char* markerPath = "/data/pscordia/daemon_installed.txt");

/**
 * Reads the verified VERSION= receipt written by a successful daemon install.
 * Returns empty string if absent or unreadable.
 */
std::string readInstalledDaemonReceiptVersion(const char* markerPath = "/data/pscordia/daemon_installed.txt");

/**
 * Strict FTP helpers exposed for loopback fault-injection tests (FTP-1..FTP-3).
 */
FtpDownloadResult ftpDownloadFromLoopback(uint16_t port,
                                          const std::string& remotePath,
                                          size_t maxBytes,
                                          int totalTimeoutSec = 10);

constexpr const char* kDaemonInstalledMarkerPath = "/data/pscordia/daemon_installed.txt";
constexpr const char* kInstalledAudioPluginPath = "/data/GoldHEN/plugins/pscordia_audio.prx";
constexpr size_t kMaxPluginsIniBytes = 64u * 1024u;

}  // namespace pscordia
