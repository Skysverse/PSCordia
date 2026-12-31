#include "pscordia/core/config.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/daemon/daemon_runtime.hpp"
#include "pscordia/discord/remote_auth.hpp"
#include "pscordia/ipc/audio_frame_bridge.hpp"
#include "pscordia/ipc/ipc_client.hpp"
#include "pscordia/ipc/ipc_protocol.hpp"
#include "pscordia/platform/ps4_audio.hpp"
#include "pscordia/ui/video_decoder_client.hpp"
#include "pscordia/platform/ps4_daemon_installer.hpp"
#include "pscordia/platform/ps4_ime.hpp"
#include "pscordia/platform/ps4_pad.hpp"
#include "pscordia/platform/ps4_system.hpp"
#include "pscordia/ui/app_ui.hpp"
#include "pscordia/ui/avatar_cache.hpp"
#include "pscordia/ui/chat_image_cache.hpp"

#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <fcntl.h>
#include <mutex>
#include <unistd.h>

namespace {

void writeCrashLog(int sig) {
    char buf[48];
    int idx = 0;
    const char prefix[] = "\n[CRASH] signal=";
    for (size_t i = 0; i < sizeof(prefix) - 1; ++i) {
        buf[idx++] = prefix[i];
    }

    int s = sig;
    if (s < 0) {
        buf[idx++] = '-';
        s = -s;
    }
    char num[16];
    int nlen = 0;
    do {
        num[nlen++] = static_cast<char>('0' + (s % 10));
        s /= 10;
    } while (s > 0 && nlen < 16);
    for (int i = nlen - 1; i >= 0; --i) {
        buf[idx++] = num[i];
    }
    buf[idx++] = '\n';

    const int fd = open("/data/pscordia/pscordia_ui.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        (void)write(fd, buf, static_cast<size_t>(idx));
        close(fd);
    }
}

void crashSignalHandler(int sig) {
    writeCrashLog(sig);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

}  // namespace

int main(int /*argc*/, char* /*argv*/[]) {
    using namespace pscordia;

    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGSEGV, &crashSignalHandler);
    std::signal(SIGABRT, &crashSignalHandler);
    std::signal(SIGBUS, &crashSignalHandler);
    std::signal(SIGILL, &crashSignalHandler);
    std::signal(SIGFPE, &crashSignalHandler);

    ensureDataDirectory(kDefaultDataDir);
    Logger::instance().setFilePath(kDefaultUiLogPath, true);
    PSC_LOG_INFO("UI-MAIN", "PSCordia UI starting...");

    Ps4System sys;
    AppUi ui;
    if (!ui.init(kDefaultFontPath, kDefaultLogoBmpPath)) {
        PSC_LOG_ERROR("UI-MAIN", "AppUi::init failed, exiting cleanly");
        SDL_Delay(1500);
        sys.exitApp();
    }

    sys.initAfterSdl();

    AppConfig localCfg;
    std::string loadedPath;
    std::string cfgErr;
    const bool hasValidConfig = loadConfigWithFallback(localCfg, loadedPath, cfgErr);
    Logger::instance().setFilePath(kDefaultUiLogPath, localCfg.logToFile);

    Ps4Pad pad;
    pad.init(sys.userId());

    Ps4Ime ime;

    IpcClient ipcClient;
    ipcClient.setPort(localCfg.ipcPort);

    VideoDecoderClient videoClient;
    videoClient.setPort(kDefaultVideoPort);

    AvatarCache avatarCache;
    avatarCache.start(localCfg.verifyTls);

    ChatImageCache chatImageCache;
    chatImageCache.start(localCfg.verifyTls);

    auto makeUiRelayAudioCfg = [](const AudioConfig& src) -> AudioConfig {
        AudioConfig c = src;
        if (c.outputPort == AudioOutPortPreference::Bgm) {
            // Keep PSCD00001 on Voice so it never collides with PSCD00002's singleton BGM port.
            c.outputPort = AudioOutPortPreference::Voice;
        }
        c.inputGain = 1.0f;
        c.outputVolume = 1.0f;
        return c;
    };

    RemoteAuthClient remoteAuth;
    DaemonRuntime embeddedDaemon;
    Ps4Audio fgAudio;
    AudioFrameClient audioClient;
    bool fgAudioActive = false;
    const uint64_t uiStartMs = SDL_GetTicks64();

    // Single-phase async GoldHEN FTP installer state (THR-1 / UPD-2).
    enum class InstallPhase : int { Idle = 0, Running = 1, Finished = 2 };
    std::atomic<int> installPhase{static_cast<int>(InstallPhase::Idle)};
    std::atomic<bool> cancelInstall{false};
    std::mutex installMsgMutex;
    std::string installResultMsg;
    bool installResultOk = false;
    LargeStackThread installThread;

    uint64_t nextFgAudioRetryMs = 0;
    uint64_t nextEmbeddedRetryMs = 0;
    uint64_t embeddedRetryBackoffMs = 1000;

    UiViewState view;
    {
        const DaemonInstallReceipt rec = readInstalledDaemonReceipt();
        view.installedReceiptVersion = rec.version;
        view.installedOnInstanceId = rec.instanceId;
    }
    view.uiSpanish = (localCfg.uiLanguage == "es");
    view.uiTheme = localCfg.uiTheme;
    view.autoOpenStage = localCfg.autoOpenStage;
    view.notificationsEnabled = localCfg.notificationsEnabled;
    view.audioOutputPort = localCfg.audio.outputPort;
    view.streamQuality = localCfg.stream.quality;
    view.startMuted = localCfg.audio.startMuted;
    bool running = true;
    bool wasConnected = false;
    bool triedDaemonLaunch = false;
    bool pendingConfigReload = false;

    enum class ImeTarget {
        None,
        ChatMessage,
        LoginEmail,
        LoginPassword,
        LoginMfaCode
    };
    ImeTarget imeTarget = ImeTarget::None;

    auto applyNewLoginToken = [&](const std::string& newTok, AccountType acct, const std::string& ua) {
        if (newTok.empty()) return;
        AppConfig diskCfg;
        std::string diskPath, diskErr;
        if (loadConfigWithFallback(diskCfg, diskPath, diskErr)) {
            localCfg = diskCfg;
            loadedPath = diskPath;
        }
        localCfg.token = newTok;
        localCfg.accountType = acct;
        if (!ua.empty()) {
            localCfg.userAgent = ua;
        }
        localCfg.clientBuildNumber = 480000;
        localCfg.gatewayUrl = (acct == AccountType::Bot)
            ? "wss://gateway.discord.gg/?v=10&encoding=json"
            : "wss://gateway.discord.gg/?v=9&encoding=json";
        localCfg.restBaseUrl = (acct == AccountType::Bot)
            ? "https://discord.com/api/v10"
            : "https://discord.com/api/v9";
        localCfg.uiLanguage = view.uiSpanish ? "es" : "en";
        localCfg.uiTheme = view.uiTheme;
        localCfg.autoOpenStage = view.autoOpenStage;
        localCfg.notificationsEnabled = view.notificationsEnabled;
        localCfg.stream.quality = view.streamQuality;
        localCfg.audio.startMuted = view.startMuted;

        const std::string targetPath = loadedPath.empty() ? kDefaultConfigPath : loadedPath;
        std::string saveErr;
        if (saveConfig(targetPath, localCfg, saveErr)) {
            PSC_LOG_INFO("UI-MAIN", "Saved Discord session token to " + targetPath);
            view.bannerError.clear();
            view.loginPassword.clear();
            view.loginMfaTicket.clear();
            view.loginStatusText.clear();
            view.loginStatusIsError = false;
            view.showQrLoginOverlay = false;
            remoteAuth.stop();
            if (view.daemonConnected) {
                ipcClient.sendCommand(ipc::makeCmdReloadConfig());
            } else {
                pendingConfigReload = true;
            }
        } else {
            view.loginStatusText = saveErr;
            view.loginStatusIsError = true;
        }
    };

    auto openQrLogin = [&]() {
        view.showSettingsOverlay = false;
        view.showLogOverlay = false;
        view.showStreamOverlay = false;
        view.showQrLoginOverlay = true;
        view.loginStatusIsError = false;
        remoteAuth.start(localCfg);
    };

    if (!hasValidConfig) {
        openQrLogin();
    }

    const bool daemonInstalled = sys.isDaemonInstalled("PSCD00002");
    if (!daemonInstalled) {
        triedDaemonLaunch = true;
    }

    while (running) {
        const uint64_t frameStartMs = SDL_GetTicks64();
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                running = false;
            }
        }

        if (installPhase.load(std::memory_order_acquire) == static_cast<int>(InstallPhase::Finished)) {
            if (installThread.joinable()) {
                installThread.join();
            }
            std::string finishedMsg;
            bool finishedOk = false;
            {
                std::lock_guard<std::mutex> lk(installMsgMutex);
                finishedMsg = installResultMsg;
                finishedOk = installResultOk;
            }
            if (finishedOk) {
                const DaemonInstallReceipt rec = readInstalledDaemonReceipt();
                view.installPendingRestart = true;
                view.installedDuringThisUiRun = true;
                view.installedReceiptVersion = rec.version.empty() ? view.installedReceiptVersion : rec.version;
                view.installedOnInstanceId = rec.instanceId.empty() ? view.snapshot.daemonInstanceId : rec.instanceId;
                view.daemonOutdated = false;
                view.confirmDowngradeArmed = false;
            }
            view.settingsNotice = finishedMsg;
            view.settingsNoticeIsError = !finishedOk;
            installPhase.store(static_cast<int>(InstallPhase::Idle), std::memory_order_release);
        }

        const uint64_t nowMs = SDL_GetTicks64();
        ipcClient.update(nowMs);
        if (daemonInstalled && !ipcClient.isConnected() && !triedDaemonLaunch && (nowMs - uiStartMs) >= 500) {
            triedDaemonLaunch = true;
            sys.tryLaunchDaemon("PSCD00002");
        }
        const uint64_t fallbackDelayMs = daemonInstalled ? 5000u : 200u;
        if (!ipcClient.isConnected() && !embeddedDaemon.isRunning() &&
            (nowMs - uiStartMs) >= fallbackDelayMs && nowMs >= nextEmbeddedRetryMs) {
            PSC_LOG_INFO("UI-MAIN", "Starting embedded DaemonRuntime (closing PSCordia stops voice/call; install PSCD00002 for background audio in games)");
            if (embeddedDaemon.start(sys.userId(), true, true)) {
                embeddedRetryBackoffMs = 1000;
                nextEmbeddedRetryMs = nowMs + 1000;
            } else {
                nextEmbeddedRetryMs = nowMs + embeddedRetryBackoffMs;
                embeddedRetryBackoffMs = std::min<uint64_t>(5000, embeddedRetryBackoffMs * 2);
            }
        }
        view.daemonConnected = ipcClient.isConnected();
        if (!view.daemonConnected) {
            if (view.hasValidSnapshot) {
                view.snapshot = DaemonStateSnapshot{};
            }
            view.hasValidSnapshot = false;
            view.daemonOutdated = false;
            view.daemonNewer = false;
            view.confirmDowngradeArmed = false;
        }
        // Wait for confirmed identity snapshot before classifying daemon as external and opening fgAudio (IPC-1).
        view.daemonIsExternal = view.daemonConnected && !embeddedDaemon.isRunning() &&
                                view.hasValidSnapshot && !view.snapshot.isEmbedded;
        if (view.daemonIsExternal && !fgAudioActive && nowMs >= nextFgAudioRetryMs) {
            if (fgAudio.init(sys.userId(), makeUiRelayAudioCfg(localCfg.audio), false, false) &&
                fgAudio.waitForOutputReady(250)) {
                audioClient.setActive(true, &fgAudio, kDefaultAudioBridgePort);
                fgAudioActive = true;
                nextFgAudioRetryMs = 0;
            } else {
                fgAudio.shutdown();
                nextFgAudioRetryMs = nowMs + 1000u;
            }
        } else if (!view.daemonIsExternal && fgAudioActive) {
            audioClient.setActive(false, nullptr);
            fgAudio.shutdown();
            fgAudioActive = false;
            nextFgAudioRetryMs = 0;
        }

        if (view.daemonConnected && !wasConnected) {
            if (pendingConfigReload) {
                ipcClient.sendCommand(ipc::makeCmdReloadConfig());
                pendingConfigReload = false;
            }
            ipcClient.sendCommand(ipc::makeCmdGetState());
            PSC_LOG_INFO("UI-MAIN", "Sent initial get_state to daemon");
        }
        wasConnected = view.daemonConnected;

        nlohmann::json ipcEv;
        while (ipcClient.popEvent(ipcEv)) {
            if (!ipcEv.is_object() || !ipcEv.contains("event") || !ipcEv["event"].is_string()) {
                continue;
            }
            const std::string evName = ipcEv["event"].get<std::string>();
            if (evName == "state_snapshot") {
                DaemonStateSnapshot parsedSnap;
                if (ipc::parseStateSnapshotSafe(ipcEv, parsedSnap)) {
                    const std::string prevVer = view.snapshot.daemonVersion;
                    const std::string prevInstId = view.snapshot.daemonInstanceId;
                    view.snapshot = std::move(parsedSnap);
                    view.hasValidSnapshot = true;
                    if (view.snapshot.daemonVersion != prevVer || view.snapshot.daemonInstanceId != prevInstId) {
                        view.confirmDowngradeArmed = false;
                    }
                    view.daemonIsExternal = view.daemonConnected && !embeddedDaemon.isRunning() && !view.snapshot.isEmbedded;
                    const DaemonVersionRelation verRel =
                        ipc::compareDaemonVersion(view.snapshot, kDaemonBuildVersion);
                    if (view.daemonIsExternal) {
                        if (view.installedDuringThisUiRun) {
                            // Keep pending restart across Same/Newer snapshots from the SAME running daemon instance (UPD-2).
                            const bool differentInstance =
                                !view.snapshot.daemonInstanceId.empty() &&
                                !view.installedOnInstanceId.empty() &&
                                view.snapshot.daemonInstanceId != view.installedOnInstanceId;
                            if (differentInstance) {
                                view.installPendingRestart = false;
                                view.installedDuringThisUiRun = false;
                                view.installedOnInstanceId.clear();
                            }
                        } else if (!view.installedOnInstanceId.empty() &&
                                   !view.snapshot.daemonInstanceId.empty() &&
                                   view.snapshot.daemonInstanceId == view.installedOnInstanceId) {
                            // Persisted receipt matches the currently running daemon instance across UI restarts.
                            view.installPendingRestart = true;
                        } else if (verRel == DaemonVersionRelation::Same || verRel == DaemonVersionRelation::Newer) {
                            view.installPendingRestart = false;
                        } else if (!view.installedReceiptVersion.empty() &&
                                   view.installedReceiptVersion == kDaemonBuildVersion &&
                                   (verRel == DaemonVersionRelation::Older || verRel == DaemonVersionRelation::Legacy)) {
                            view.installPendingRestart = true;
                        }
                    }
                    view.daemonNewer = view.daemonIsExternal && (verRel == DaemonVersionRelation::Newer);
                    // Notice-only update detection (UPD-1 / FTP-1): warn ONLY on Older/Legacy external daemon,
                    // never on Unknown or Newer.
                    view.daemonOutdated = view.daemonIsExternal && !view.installPendingRestart &&
                                          (verRel == DaemonVersionRelation::Older ||
                                           verRel == DaemonVersionRelation::Legacy);
                    view.bannerError.clear();
                    if (view.snapshot.voiceStatus == VoiceStatus::Connected && view.autoOpenStage) {
                        view.voiceStageMode = true;
                    }
                }
            } else if (evName == "gateway_status") {
                view.snapshot.gatewayStatus = static_cast<ConnectionStatus>(ipcEv.value("status", 0));
                if (ipcEv.contains("self_user") && ipcEv["self_user"].is_object()) {
                    view.snapshot.selfUser = userSelfFromJson(ipcEv["self_user"]);
                }
            } else if (evName == "guilds") {
                view.snapshot.guilds.clear();
                if (ipcEv.contains("guilds") && ipcEv["guilds"].is_array()) {
                    for (const auto& item : ipcEv["guilds"]) {
                        view.snapshot.guilds.push_back(guildFromJson(item));
                    }
                }
                if (view.selectedGuildIdx > static_cast<int>(view.snapshot.guilds.size())) {
                    view.selectedGuildIdx = 0;
                }
            } else if (evName == "channels") {
                view.snapshot.activeGuildId = ipcEv.value("guild_id", view.snapshot.activeGuildId);
                view.snapshot.channels.clear();
                if (ipcEv.contains("channels") && ipcEv["channels"].is_array()) {
                    for (const auto& item : ipcEv["channels"]) {
                        view.snapshot.channels.push_back(channelFromJson(item));
                    }
                }
                view.selectedChannelIdx = 0;
            } else if (evName == "messages") {
                view.snapshot.activeChannelId = ipcEv.value("channel_id", view.snapshot.activeChannelId);
                view.snapshot.messages.clear();
                if (ipcEv.contains("messages") && ipcEv["messages"].is_array()) {
                    for (const auto& item : ipcEv["messages"]) {
                        view.snapshot.messages.push_back(messageFromJson(item));
                    }
                }
                view.messageScrollOffset = 0;
            } else if (evName == "message_create") {
                if (ipcEv.contains("message") && ipcEv["message"].is_object()) {
                    Message m = messageFromJson(ipcEv["message"]);
                    if (m.channelId == view.snapshot.activeChannelId) {
                        bool dup = false;
                        if (!m.id.empty()) {
                            for (const auto& existing : view.snapshot.messages) {
                                if (existing.id == m.id) {
                                    dup = true;
                                    break;
                                }
                            }
                        }
                        if (!dup) {
                            view.snapshot.messages.push_back(std::move(m));
                            if (view.snapshot.messages.size() > 60) {
                                view.snapshot.messages.erase(view.snapshot.messages.begin());
                            }
                        }
                    }
                }
            } else if (evName == "voice_status") {
                const VoiceStatus prevVs = view.snapshot.voiceStatus;
                view.snapshot.voiceStatus = static_cast<VoiceStatus>(ipcEv.value("status", 0));
                view.snapshot.voiceGuildId = ipcEv.value("guild_id", "");
                view.snapshot.voiceChannelId = ipcEv.value("channel_id", "");
                view.snapshot.voiceChannelName = ipcEv.value("channel_name", "");
                view.snapshot.micMuted = ipcEv.value("mic_muted", false);
                view.snapshot.daveActive = ipcEv.value("dave_active", false);
                if (prevVs != VoiceStatus::Connected && view.snapshot.voiceStatus == VoiceStatus::Connected) {
                    if (view.autoOpenStage) {
                        view.voiceStageMode = true;
                    }
                    view.selectedParticipantIdx = 0;
                } else if (view.snapshot.voiceStatus == VoiceStatus::Disconnected) {
                    view.voiceStageMode = false;
                    view.spotlightMode = false;
                }
            } else if (evName == "voice_speaking") {
                view.snapshot.micRms = ipcEv.value("mic_rms", 0.0f);
                view.snapshot.rxRms = ipcEv.value("rx_rms", 0.0f);
                view.snapshot.speakers.clear();
                if (ipcEv.contains("speakers") && ipcEv["speakers"].is_array()) {
                    for (const auto& item : ipcEv["speakers"]) {
                        view.snapshot.speakers.push_back(voiceSpeakerFromJson(item));
                    }
                }
                if (view.selectedParticipantIdx >= static_cast<int>(view.snapshot.speakers.size())) {
                    view.selectedParticipantIdx = std::max(0, static_cast<int>(view.snapshot.speakers.size()) - 1);
                }
            } else if (evName == "logs") {
                view.snapshot.recentLogs.clear();
                if (ipcEv.contains("logs") && ipcEv["logs"].is_array()) {
                    for (const auto& l : ipcEv["logs"]) {
                        if (l.is_string()) view.snapshot.recentLogs.push_back(l.get<std::string>());
                    }
                }
            } else if (evName == "stream_status") {
                view.snapshot.streamStatus = static_cast<StreamStatus>(ipcEv.value("status", 0));
                view.snapshot.activeStreamKey = ipcEv.value("stream_key", "");
                view.snapshot.activeStreamLabel = ipcEv.value("label", "");
                if (view.snapshot.streamStatus == StreamStatus::Idle ||
                    view.snapshot.streamStatus == StreamStatus::Error) {
                    view.watchingStreamRequested = false;
                    view.watchingVideo = false;
                    view.spotlightMode = false;
                }
            } else if (evName == "active_streams") {
                view.snapshot.availableStreams.clear();
                if (ipcEv.contains("streams") && ipcEv["streams"].is_array()) {
                    for (const auto& item : ipcEv["streams"]) {
                        view.snapshot.availableStreams.push_back(activeStreamFromJson(item));
                    }
                }
                if (view.selectedStreamIdx >= static_cast<int>(view.snapshot.availableStreams.size())) {
                    view.selectedStreamIdx = 0;
                }
            } else if (evName == "audio_diag") {
                const std::string diag = ipcEv.value("status", "");
                if (fgAudioActive) {
                    view.settingsNotice = "AUD(UI): " + fgAudio.diagnosticStatus() + " | DMN: " + diag;
                    view.settingsNoticeIsError = false;
                } else if (!diag.empty()) {
                    view.settingsNotice = "AUD: " + diag;
                    view.settingsNoticeIsError = false;
                }
            } else if (evName == "error") {
                view.bannerError = ipcEv.value("message", "Error del daemon");
            }
        }

        if (!view.snapshot.selfUser.id.empty() && !view.snapshot.selfUser.avatar.empty()) {
            avatarCache.request(view.snapshot.selfUser.id, view.snapshot.selfUser.avatar);
        }
        for (const auto& sp : view.snapshot.speakers) {
            if (!sp.userId.empty() && !sp.avatar.empty()) {
                avatarCache.request(sp.userId, sp.avatar);
            }
        }
        for (const auto& msg : view.snapshot.messages) {
            if (!msg.authorId.empty() && !msg.authorAvatar.empty()) {
                avatarCache.request(msg.authorId, msg.authorAvatar);
            }
        }
        avatarCache.pumpUploads(ui.renderer());

        // Prioritize visible chat window and cap preload <=20 images so LRU (27 slots) is not thrashed (IMG-3).
        const int msgTotal = static_cast<int>(view.snapshot.messages.size());
        if (msgTotal > 0) {
            constexpr int kMaxPreloadImagesPerPass = 20;
            int requestedImages = 0;
            const int anchorIdx = std::max(0, std::min(msgTotal - 1, msgTotal - 1 - view.messageScrollOffset));
            const int backLimit = std::max(0, anchorIdx - 14);
            for (int mi = anchorIdx; mi >= backLimit && requestedImages < kMaxPreloadImagesPerPass; --mi) {
                for (const auto& att : view.snapshot.messages[static_cast<size_t>(mi)].attachments) {
                    if (att.isImage && requestedImages < kMaxPreloadImagesPerPass) {
                        chatImageCache.request(att);
                        ++requestedImages;
                    }
                }
            }
            const int fwdLimit = std::min(msgTotal - 1, anchorIdx + 4);
            for (int mi = anchorIdx + 1; mi <= fwdLimit && requestedImages < kMaxPreloadImagesPerPass; ++mi) {
                for (const auto& att : view.snapshot.messages[static_cast<size_t>(mi)].attachments) {
                    if (att.isImage && requestedImages < kMaxPreloadImagesPerPass) {
                        chatImageCache.request(att);
                        ++requestedImages;
                    }
                }
            }
        }
        chatImageCache.pumpUploads(ui.renderer());

        const bool shouldReceiveVideo =
            view.watchingStreamRequested || (view.snapshot.streamStatus == StreamStatus::Watching);
        videoClient.setActive(shouldReceiveVideo);
        if (shouldReceiveVideo) {
            Yuv420Frame vidFrame;
            if (videoClient.takeLatestFrame(vidFrame)) {
                ui.updateVideoFrame(vidFrame);
                view.watchingVideo = true;
                view.videoW = vidFrame.width;
                view.videoH = vidFrame.height;
            }
        } else {
            view.watchingVideo = false;
        }

        if (view.showQrLoginOverlay) {
            view.qrAuth = remoteAuth.snapshot();
            if (view.qrAuth.status == RemoteAuthStatus::Success) {
                const AccountType newAcct = remoteAuth.consumeAccountType();
                const std::string newUa = remoteAuth.consumeUserAgent();
                const std::string newTok = remoteAuth.consumeToken();
                remoteAuth.stop();
                applyNewLoginToken(newTok, newAcct, newUa);
            }
        }

        // Procesar teclado virtual PS4 si está abierto
        if (ime.isRunning()) {
            std::string composed;
            const ImeState imeSt = ime.poll(composed);
            if (imeSt == ImeState::Confirmed) {
                if (imeTarget == ImeTarget::ChatMessage) {
                    if (!composed.empty() && !view.snapshot.activeChannelId.empty()) {
                        ipcClient.sendCommand(ipc::makeCmdSendMessage(view.snapshot.activeChannelId, composed));
                    }
                } else if (imeTarget == ImeTarget::LoginEmail) {
                    view.loginEmail = composed;
                    view.loginMfaTicket.clear();
                    view.loginStatusText.clear();
                    view.loginStatusIsError = false;
                } else if (imeTarget == ImeTarget::LoginPassword) {
                    view.loginPassword = composed;
                    view.loginMfaTicket.clear();
                    view.loginStatusText.clear();
                    view.loginStatusIsError = false;
                } else if (imeTarget == ImeTarget::LoginMfaCode && !composed.empty() && !view.loginMfaTicket.empty()) {
                    view.loginBusy = true;
                    ui.render(view, &avatarCache, &chatImageCache);
                    const auto res = submitMfaTotpCode(localCfg, view.loginMfaTicket, composed);
                    view.loginBusy = false;
                    if (res.outcome == DirectLoginOutcome::Success) {
                        applyNewLoginToken(res.token, AccountType::User, "");
                    } else {
                        view.loginStatusText = res.error;
                        view.loginStatusIsError = true;
                    }
                }
                imeTarget = ImeTarget::None;
            } else if (imeSt == ImeState::Canceled || imeSt == ImeState::Error) {
                imeTarget = ImeTarget::None;
            }
        } else {
            pad.update();

            const bool inVoiceStage =
                view.voiceStageMode && (view.snapshot.voiceStatus != VoiceStatus::Disconnected);

            if (pad.justPressed(PadButton::Options) && !view.spotlightMode && !view.showQrLoginOverlay) {
                view.showSettingsOverlay = false;
                view.showLogOverlay = !view.showLogOverlay;
                if (view.showLogOverlay && view.daemonConnected) {
                    ipcClient.sendCommand(ipc::makeCmdGetLogs());
                }
            }
            if (pad.justPressed(PadButton::L3) && !view.spotlightMode && !view.showQrLoginOverlay) {
                view.showLogOverlay = false;
                view.showStreamOverlay = false;
                view.showSettingsOverlay = !view.showSettingsOverlay;
                if (!view.installPendingRestart &&
                    installPhase.load(std::memory_order_acquire) == static_cast<int>(InstallPhase::Idle)) {
                    view.settingsNotice.clear();
                    view.settingsNoticeIsError = false;
                }
            }
            if (pad.justPressed(PadButton::R3) && !view.spotlightMode) {
                if (view.showQrLoginOverlay) {
                    remoteAuth.stop();
                    view.showQrLoginOverlay = false;
                } else {
                    openQrLogin();
                }
            }

            if (view.showQrLoginOverlay) {
                if (pad.justPressed(PadButton::Circle)) {
                    remoteAuth.stop();
                    view.loginPassword.clear();
                    view.loginMfaTicket.clear();
                    view.showQrLoginOverlay = false;
                } else if (pad.justPressed(PadButton::R1)) {
                    remoteAuth.start(localCfg);
                } else if (pad.justPressed(PadButton::Square)) {
                    imeTarget = ImeTarget::LoginEmail;
                    ime.open(sys.userId(),
                             view.uiSpanish ? "Discord - Correo o Telefono" : "Discord - Email or Phone",
                             "user@example.com",
                             view.loginEmail, 160);
                } else if (pad.justPressed(PadButton::Triangle)) {
                    imeTarget = ImeTarget::LoginPassword;
                    ime.open(sys.userId(),
                             view.uiSpanish ? "Discord - Contrasena" : "Discord - Password",
                             view.uiSpanish ? "Tu contrasena..." : "Your password...",
                             "", 160);
                } else if (pad.justPressed(PadButton::Cross)) {
                    if (!view.loginMfaTicket.empty()) {
                        imeTarget = ImeTarget::LoginMfaCode;
                        ime.open(sys.userId(),
                                 view.uiSpanish ? "Codigo 2FA de Discord (6 digitos)" : "Discord 2FA Code (6 digits)",
                                 "123456", "", 16);
                    } else if (!view.loginEmail.empty() && !view.loginPassword.empty()) {
                        view.loginBusy = true;
                        view.loginStatusText = view.uiSpanish
                            ? "Conectando con Discord..." : "Signing in to Discord...";
                        view.loginStatusIsError = false;
                        ui.render(view, &avatarCache, &chatImageCache);

                        const auto res = loginWithEmailPassword(localCfg, view.loginEmail, view.loginPassword);
                        view.loginBusy = false;
                        if (res.outcome == DirectLoginOutcome::Success) {
                            applyNewLoginToken(res.token, AccountType::User, "");
                        } else if (res.outcome == DirectLoginOutcome::NeedsMfa) {
                            view.loginMfaTicket = res.mfaTicket;
                            view.loginStatusText = view.uiSpanish
                                ? "Cuenta con 2FA! Ingresa tu codigo de 6 digitos..."
                                : "2FA enabled! Enter your 6-digit authenticator code...";
                            view.loginStatusIsError = false;
                            imeTarget = ImeTarget::LoginMfaCode;
                            ime.open(sys.userId(),
                                     view.uiSpanish ? "Codigo 2FA de Discord (6 digitos)" : "Discord 2FA Code (6 digits)",
                                     "123456", "", 16);
                        } else {
                            view.loginStatusText = res.error;
                            view.loginStatusIsError = true;
                        }
                    } else {
                        view.loginStatusText = view.uiSpanish
                            ? "Primero escribe Correo [Cuadrado] y Contrasena [Triangulo], o escanea el QR Wi-Fi."
                            : "Enter Email [Square] and Password [Triangle] first, or scan the Wi-Fi QR on the right.";
                        view.loginStatusIsError = true;
                    }
                }
            } else if (view.showSettingsOverlay) {
                if (pad.justPressed(PadButton::Circle)) {
                    view.showSettingsOverlay = false;
                    view.confirmDowngradeArmed = false;
                } else if (pad.justPressed(PadButton::Up)) {
                    view.selectedSettingIdx = (view.selectedSettingIdx + 9) % 10;
                    view.confirmDowngradeArmed = false;
                } else if (pad.justPressed(PadButton::Down)) {
                    view.selectedSettingIdx = (view.selectedSettingIdx + 1) % 10;
                    view.confirmDowngradeArmed = false;
                } else if (pad.justPressed(PadButton::Left) || pad.justPressed(PadButton::Right) ||
                           pad.justPressed(PadButton::Cross)) {
                    const int dir = pad.justPressed(PadButton::Left) ? -1 : 1;
                    if (view.selectedSettingIdx == 0) {
                        view.uiSpanish = !view.uiSpanish;
                        localCfg.uiLanguage = view.uiSpanish ? "es" : "en";
                    } else if (view.selectedSettingIdx == 1) {
                        constexpr UiTheme kThemes[5] = {
                            UiTheme::Blurple,
                            UiTheme::Midnight,
                            UiTheme::PsBlue,
                            UiTheme::Emerald,
                            UiTheme::Crimson
                        };
                        int cur = 0;
                        for (int ti = 0; ti < 5; ++ti) {
                            if (kThemes[ti] == view.uiTheme) { cur = ti; break; }
                        }
                        view.uiTheme = kThemes[(cur + dir + 5) % 5];
                        AppConfig diskCfg;
                        std::string diskPath, diskErr;
                        if (loadConfigWithFallback(diskCfg, diskPath, diskErr)) {
                            localCfg = diskCfg;
                            loadedPath = diskPath;
                        }
                        localCfg.uiTheme = view.uiTheme;
                        const std::string targetPath = loadedPath.empty() ? kDefaultConfigPath : loadedPath;
                        std::string saveErr;
                        if (saveConfig(targetPath, localCfg, saveErr)) {
                            view.settingsNotice = view.uiSpanish
                                ? std::string("Tema actualizado: ") + uiThemeToString(view.uiTheme)
                                : std::string("Theme updated: ") + uiThemeToString(view.uiTheme);
                            view.settingsNoticeIsError = false;
                        } else {
                            view.settingsNotice = saveErr;
                            view.settingsNoticeIsError = true;
                        }
                    } else if (view.selectedSettingIdx == 2) {
                        view.autoOpenStage = !view.autoOpenStage;
                        localCfg.autoOpenStage = view.autoOpenStage;
                    } else if (view.selectedSettingIdx == 3 && pad.justPressed(PadButton::Cross)) {
                        if (view.daemonConnected && ipcClient.sendCommand(ipc::makeCmdTestAudio())) {
                            view.settingsNotice = view.uiSpanish
                                ? "Tono de prueba enviado (Audio Auto: App + XMB + Juego)."
                                : "Test chime sent (Auto Audio: UI + XMB + Game).";
                            view.settingsNoticeIsError = false;
                        } else {
                            view.settingsNotice = view.uiSpanish
                                ? "No se pudo enviar el tono (daemon desconectado o error IPC)."
                                : "Could not send test chime (daemon disconnected or IPC error).";
                            view.settingsNoticeIsError = true;
                        }
                    } else if (view.selectedSettingIdx == 4) {
                        constexpr StreamQualityPreset kPresets[4] = {
                            StreamQualityPreset::Balanced720p60,
                            StreamQualityPreset::LowBandwidth720p60,
                            StreamQualityPreset::Smooth540p60,
                            StreamQualityPreset::Pro1080p60
                        };
                        int cur = 0;
                        for (int qi = 0; qi < 4; ++qi) {
                            if (kPresets[qi] == view.streamQuality) { cur = qi; break; }
                        }
                        view.streamQuality = kPresets[(cur + dir + 4) % 4];
                        AppConfig diskCfg;
                        std::string diskPath, diskErr;
                        if (loadConfigWithFallback(diskCfg, diskPath, diskErr)) {
                            localCfg = diskCfg;
                            loadedPath = diskPath;
                        }
                        localCfg.stream.quality = view.streamQuality;
                        const std::string targetPath = loadedPath.empty() ? kDefaultConfigPath : loadedPath;
                        std::string saveErr;
                        if (saveConfig(targetPath, localCfg, saveErr)) {
                            view.settingsNotice = view.uiSpanish
                                ? std::string("Calidad Go Live actualizada: ") + streamQualityToString(view.streamQuality)
                                : std::string("Go Live quality updated: ") + streamQualityToString(view.streamQuality);
                            view.settingsNoticeIsError = false;
                            if (view.daemonConnected) {
                                ipcClient.sendCommand(ipc::makeCmdReloadConfig());
                            }
                        } else {
                            view.settingsNotice = saveErr;
                            view.settingsNoticeIsError = true;
                        }
                    } else if (view.selectedSettingIdx == 5) {
                        view.startMuted = !view.startMuted;
                        localCfg.audio.startMuted = view.startMuted;
                    } else if (view.selectedSettingIdx == 6) {
                        view.notificationsEnabled = !view.notificationsEnabled;
                        AppConfig diskCfg;
                        std::string diskPath, diskErr;
                        if (loadConfigWithFallback(diskCfg, diskPath, diskErr)) {
                            localCfg = diskCfg;
                            loadedPath = diskPath;
                        }
                        localCfg.notificationsEnabled = view.notificationsEnabled;
                        const std::string targetPath = loadedPath.empty() ? kDefaultConfigPath : loadedPath;
                        std::string saveErr;
                        if (saveConfig(targetPath, localCfg, saveErr)) {
                            view.settingsNotice = view.uiSpanish
                                ? (view.notificationsEnabled ? "Notificaciones PS4: SI" : "Notificaciones PS4: NO")
                                : (view.notificationsEnabled ? "PS4 notifications: ON" : "PS4 notifications: OFF");
                            view.settingsNoticeIsError = false;
                            if (view.daemonConnected) {
                                ipcClient.sendCommand(ipc::makeCmdReloadConfig());
                            }
                        } else {
                            view.settingsNotice = saveErr;
                            view.settingsNoticeIsError = true;
                        }
                    } else if (view.selectedSettingIdx == 7 && pad.justPressed(PadButton::Cross)) {
                        openQrLogin();
                    } else if (view.selectedSettingIdx == 8 && pad.justPressed(PadButton::Cross)) {
                        if (view.installPendingRestart) {
                            view.settingsNotice = view.uiSpanish
                                ? "Ya actualizado — reinicia la PS4 para aplicar el nuevo daemon."
                                : "Already updated — restart your PS4 to apply the new daemon.";
                            view.settingsNoticeIsError = false;
                        } else if (view.daemonConnected && !view.hasValidSnapshot && !embeddedDaemon.isRunning()) {
                            // Wait for identity snapshot before writing over an unknown external daemon version (UPD-1).
                            view.settingsNotice = view.uiSpanish
                                ? "Comprobando version del daemon... Espera un momento."
                                : "Checking daemon version... Please wait.";
                            view.settingsNoticeIsError = false;
                        } else if (view.daemonNewer && !view.confirmDowngradeArmed) {
                            view.confirmDowngradeArmed = true;
                            view.settingsNotice = view.uiSpanish
                                ? "AVISO: El daemon instalado es MAS NUEVO. Pulsa [X] otra vez para bajar de version."
                                : "WARNING: Installed daemon is NEWER. Press [X] again to confirm downgrade.";
                            view.settingsNoticeIsError = true;
                        } else {
                            int expectedIdle = static_cast<int>(InstallPhase::Idle);
                            if (installPhase.compare_exchange_strong(
                                    expectedIdle, static_cast<int>(InstallPhase::Running),
                                    std::memory_order_acq_rel)) {
                                view.confirmDowngradeArmed = false;
                                cancelInstall.store(false, std::memory_order_release);
                                if (installThread.joinable()) {
                                    installThread.join();
                                }
                                {
                                    std::lock_guard<std::mutex> lk(installMsgMutex);
                                    installResultMsg = view.uiSpanish
                                        ? "Error inesperado durante la instalacion."
                                        : "Unexpected error during installation.";
                                    installResultOk = false;
                                }
                                view.settingsNotice = view.uiSpanish
                                    ? "Instalando daemon via GoldHEN FTP..."
                                    : "Installing daemon via GoldHEN FTP...";
                                view.settingsNoticeIsError = false;
                                const bool esCopy = view.uiSpanish;
                                const std::string instIdCopy = view.snapshot.daemonInstanceId;
                                const bool started = installThread.start([&, esCopy, instIdCopy]() {
                                    struct PhaseGuard {
                                        std::atomic<int>& phase;
                                        ~PhaseGuard() noexcept {
                                            phase.store(static_cast<int>(InstallPhase::Finished), std::memory_order_release);
                                        }
                                    } guard{installPhase};
                                    std::string instMsg;
                                    const bool ok = installBundledDaemonViaGoldHenFtp(instMsg, esCopy, &cancelInstall, instIdCopy);
                                    std::lock_guard<std::mutex> lk(installMsgMutex);
                                    installResultMsg = instMsg;
                                    installResultOk = ok;
                                }, 256u * 1024u);
                                if (!started) {
                                    installPhase.store(static_cast<int>(InstallPhase::Idle), std::memory_order_release);
                                    view.settingsNotice = view.uiSpanish
                                        ? "No se pudo iniciar el hilo del instalador."
                                        : "Failed to start installer thread.";
                                    view.settingsNoticeIsError = true;
                                }
                            }
                        }
                    } else if (view.selectedSettingIdx == 9 && pad.justPressed(PadButton::Cross)) {
                        AppConfig diskCfg;
                        std::string diskPath, diskErr;
                        if (loadConfigWithFallback(diskCfg, diskPath, diskErr)) {
                            localCfg = diskCfg;
                            loadedPath = diskPath;
                        }
                        localCfg.uiLanguage = view.uiSpanish ? "es" : "en";
                        localCfg.uiTheme = view.uiTheme;
                        localCfg.autoOpenStage = view.autoOpenStage;
                        localCfg.notificationsEnabled = view.notificationsEnabled;
                        localCfg.stream.quality = view.streamQuality;
                        localCfg.audio.startMuted = view.startMuted;

                        const std::string targetPath = loadedPath.empty() ? kDefaultConfigPath : loadedPath;
                        std::string saveErr;
                        if (saveConfig(targetPath, localCfg, saveErr)) {
                            view.settingsNotice = view.uiSpanish
                                ? "Ajustes guardados y aplicados."
                                : "Settings saved and applied.";
                            view.settingsNoticeIsError = false;
                            if (view.daemonConnected) {
                                ipcClient.sendCommand(ipc::makeCmdReloadConfig());
                            }
                        } else {
                            view.settingsNotice = saveErr;
                            view.settingsNoticeIsError = true;
                        }
                    }
                }
            } else if (view.spotlightMode) {
                if (pad.justPressed(PadButton::Circle)) {
                    view.spotlightMode = false;
                } else if (pad.justPressed(PadButton::Square) && view.daemonConnected) {
                    ipcClient.sendCommand(ipc::makeCmdSetMute(!view.snapshot.micMuted));
                } else if (pad.justPressed(PadButton::Triangle) && view.daemonConnected) {
                    ipcClient.sendCommand(ipc::makeCmdStopStream());
                    view.spotlightMode = false;
                    view.watchingStreamRequested = false;
                    view.watchingVideo = false;
                }
            } else if (view.showLogOverlay) {
                if (pad.justPressed(PadButton::Circle)) {
                    view.showLogOverlay = false;
                }
            } else if (view.showStreamOverlay) {
                if (pad.justPressed(PadButton::Circle) || pad.justPressed(PadButton::Square) ||
                    (inVoiceStage && pad.justPressed(PadButton::R2))) {
                    view.showStreamOverlay = false;
                } else if (pad.justPressed(PadButton::Up) && view.selectedStreamIdx > 0) {
                    --view.selectedStreamIdx;
                } else if (pad.justPressed(PadButton::Down) &&
                           view.selectedStreamIdx + 1 < static_cast<int>(view.snapshot.availableStreams.size())) {
                    ++view.selectedStreamIdx;
                } else if (pad.justPressed(PadButton::Cross) && view.daemonConnected &&
                           !view.snapshot.availableStreams.empty()) {
                    if (view.snapshot.voiceChannelId.empty()) {
                        view.bannerError = "Entra primero a un canal [VOZ] con [X]";
                        view.showStreamOverlay = false;
                    } else {
                        const int idx = std::max(0, std::min(view.selectedStreamIdx,
                            static_cast<int>(view.snapshot.availableStreams.size()) - 1));
                        const auto& st = view.snapshot.availableStreams[static_cast<size_t>(idx)];
                        view.snapshot.activeStreamLabel = st.username.empty() ? st.userId : st.username;
                        ipcClient.sendCommand(ipc::makeCmdWatchStream(st.streamKey));
                        view.showStreamOverlay = false;
                        view.watchingStreamRequested = true;
                        view.watchingVideo = false;
                        view.spotlightMode = true;
                    }
                }
            } else if (inVoiceStage) {
                const int peerCount = static_cast<int>(view.snapshot.speakers.size());
                if (peerCount > 0) {
                    if (pad.justPressed(PadButton::Left) && view.selectedParticipantIdx > 0) {
                        --view.selectedParticipantIdx;
                    } else if (pad.justPressed(PadButton::Right) && view.selectedParticipantIdx + 1 < peerCount) {
                        ++view.selectedParticipantIdx;
                    } else if (pad.justPressed(PadButton::Up) && view.selectedParticipantIdx - 3 >= 0) {
                        view.selectedParticipantIdx -= 3;
                    } else if (pad.justPressed(PadButton::Down) && view.selectedParticipantIdx + 3 < peerCount) {
                        view.selectedParticipantIdx += 3;
                    }

                    const int selIdx = std::max(0, std::min(view.selectedParticipantIdx, peerCount - 1));
                    auto& selPeer = view.snapshot.speakers[static_cast<size_t>(selIdx)];
                    const bool isSelf = (!view.snapshot.selfUser.id.empty() &&
                                         selPeer.userId == view.snapshot.selfUser.id);

                    if (view.daemonConnected && !isSelf) {
                        if (pad.justPressed(PadButton::L1)) {
                            const int nextVol = std::max(0, selPeer.localVolume - 10);
                            selPeer.localVolume = nextVol;
                            ipcClient.sendCommand(ipc::makeCmdSetUserVolume(selPeer.userId, nextVol));
                        } else if (pad.justPressed(PadButton::R1)) {
                            const int nextVol = std::min(200, selPeer.localVolume + 10);
                            selPeer.localVolume = nextVol;
                            ipcClient.sendCommand(ipc::makeCmdSetUserVolume(selPeer.userId, nextVol));
                        }
                    }

                    if (pad.justPressed(PadButton::Triangle) && view.daemonConnected) {
                        if (isSelf) {
                            ipcClient.sendCommand(ipc::makeCmdSetMute(!view.snapshot.micMuted));
                        } else {
                            const bool nextMute = !selPeer.localMuted;
                            selPeer.localMuted = nextMute;
                            ipcClient.sendCommand(ipc::makeCmdSetUserLocalMute(selPeer.userId, nextMute));
                        }
                    }

                    if (pad.justPressed(PadButton::Cross) && view.daemonConnected) {
                        std::string foundKey;
                        std::string foundLabel = selPeer.displayName;
                        for (const auto& st : view.snapshot.availableStreams) {
                            if (st.userId == selPeer.userId) {
                                foundKey = st.streamKey;
                                if (!st.username.empty()) {
                                    foundLabel = st.username;
                                }
                                break;
                            }
                        }
                        if (!foundKey.empty()) {
                            if (view.snapshot.activeStreamKey != foundKey ||
                                view.snapshot.streamStatus != StreamStatus::Watching) {
                                view.snapshot.activeStreamLabel = foundLabel;
                                ipcClient.sendCommand(ipc::makeCmdWatchStream(foundKey));
                                view.watchingStreamRequested = true;
                                view.watchingVideo = false;
                            }
                            view.spotlightMode = true;
                        } else if (view.watchingVideo || view.snapshot.streamStatus == StreamStatus::Watching) {
                            view.spotlightMode = true;
                        }
                    }
                }

                if (pad.justPressed(PadButton::Square) && view.daemonConnected) {
                    ipcClient.sendCommand(ipc::makeCmdSetMute(!view.snapshot.micMuted));
                }
                if (pad.justPressed(PadButton::L2)) {
                    view.voiceStageMode = false;
                }
                if (pad.justPressed(PadButton::R2) && view.daemonConnected) {
                    const bool isBroadcastingOrStarting =
                        (view.snapshot.streamStatus == StreamStatus::Broadcasting) ||
                        (view.snapshot.streamStatus == StreamStatus::Connecting && !view.watchingStreamRequested);
                    if (isBroadcastingOrStarting) {
                        ipcClient.sendCommand(ipc::makeCmdStopStream());
                    } else if (view.snapshot.voiceStatus == VoiceStatus::Connected) {
                        view.bannerError.clear();
                        ipcClient.sendCommand(ipc::makeCmdStartGoLive());
                    } else {
                        view.bannerError = view.uiSpanish
                            ? "Conecta a un canal de voz antes de usar Go Live"
                            : "Join a voice channel before using Go Live";
                    }
                }
                if (pad.justPressed(PadButton::Circle) && view.daemonConnected) {
                    ipcClient.sendCommand(ipc::makeCmdLeaveVoice());
                    view.voiceStageMode = false;
                    view.spotlightMode = false;
                }
            } else {
                if (pad.justPressed(PadButton::Triangle) && view.daemonConnected) {
                    ipcClient.sendCommand(ipc::makeCmdSetMute(!view.snapshot.micMuted));
                }
                if (pad.justPressed(PadButton::Square)) {
                    view.showStreamOverlay = !view.showStreamOverlay;
                    view.selectedStreamIdx = 0;
                }
                if (pad.justPressed(PadButton::L2)) {
                    if (view.snapshot.voiceStatus != VoiceStatus::Disconnected) {
                        view.voiceStageMode = true;
                    } else if (view.daemonConnected && view.snapshot.activeGuildId == "@me") {
                        std::string targetCid = view.snapshot.activeChannelId;
                        if (targetCid.empty() &&
                            view.selectedChannelIdx >= 0 &&
                            view.selectedChannelIdx < static_cast<int>(view.snapshot.channels.size())) {
                            targetCid = view.snapshot.channels[static_cast<size_t>(view.selectedChannelIdx)].id;
                        }
                        if (!targetCid.empty()) {
                            view.bannerError.clear();
                            ipcClient.sendCommand(ipc::makeCmdJoinVoice("@me", targetCid));
                        }
                    }
                }

                if (pad.justPressed(PadButton::L1)) {
                    int p = static_cast<int>(view.activePane);
                    view.activePane = static_cast<UiPane>((p + 2) % 3);
                }
                if (pad.justPressed(PadButton::R1)) {
                    int p = static_cast<int>(view.activePane);
                    view.activePane = static_cast<UiPane>((p + 1) % 3);
                }

                if (pad.justPressed(PadButton::R2) && view.daemonConnected) {
                    const bool isBroadcastingOrStarting =
                        (view.snapshot.streamStatus == StreamStatus::Broadcasting) ||
                        (view.snapshot.streamStatus == StreamStatus::Connecting && !view.watchingStreamRequested);
                    if (isBroadcastingOrStarting) {
                        ipcClient.sendCommand(ipc::makeCmdStopStream());
                    } else if (view.snapshot.voiceStatus == VoiceStatus::Connected) {
                        view.bannerError.clear();
                        ipcClient.sendCommand(ipc::makeCmdStartGoLive());
                    } else {
                        view.bannerError = view.uiSpanish
                            ? "Conecta a un canal de voz antes de usar Go Live"
                            : "Join a voice channel before using Go Live";
                    }
                }

                if (pad.justPressed(PadButton::Circle)) {
                    if (view.snapshot.voiceStatus != VoiceStatus::Disconnected && view.daemonConnected) {
                        ipcClient.sendCommand(ipc::makeCmdLeaveVoice());
                    } else {
                        view.activePane = UiPane::Channels;
                    }
                }

                if (pad.justPressed(PadButton::Up)) {
                    if (view.activePane == UiPane::Guilds && view.selectedGuildIdx > 0) {
                        --view.selectedGuildIdx;
                    } else if (view.activePane == UiPane::Channels && !view.snapshot.channels.empty()) {
                        if (view.selectedChannelIdx > 0) {
                            --view.selectedChannelIdx;
                        } else {
                            // Wrap to bottom so Voice Channels are 1 press away even in 100+ channel servers!
                            view.selectedChannelIdx = static_cast<int>(view.snapshot.channels.size()) - 1;
                        }
                    } else if (view.activePane == UiPane::Messages &&
                               view.messageScrollOffset + 1 < static_cast<int>(view.snapshot.messages.size())) {
                        ++view.messageScrollOffset;
                    }
                }

                if (pad.justPressed(PadButton::Down)) {
                    // Rail index 0 = DMs (@me); 1..N = snapshot.guilds[0..N-1]
                    if (view.activePane == UiPane::Guilds &&
                        view.selectedGuildIdx < static_cast<int>(view.snapshot.guilds.size())) {
                        ++view.selectedGuildIdx;
                    } else if (view.activePane == UiPane::Channels && !view.snapshot.channels.empty()) {
                        if (view.selectedChannelIdx + 1 < static_cast<int>(view.snapshot.channels.size())) {
                            ++view.selectedChannelIdx;
                        } else {
                            view.selectedChannelIdx = 0;
                        }
                    } else if (view.activePane == UiPane::Messages && view.messageScrollOffset > 0) {
                        --view.messageScrollOffset;
                    }
                }

                if (pad.justPressed(PadButton::Cross) && view.daemonConnected) {
                    if (view.activePane == UiPane::Guilds) {
                        view.bannerError.clear();
                        if (view.selectedGuildIdx == 0) {
                            ipcClient.sendCommand(ipc::makeCmdSelectGuild("@me"));
                            view.activePane = UiPane::Channels;
                        } else if (view.selectedGuildIdx > 0 &&
                                   view.selectedGuildIdx <= static_cast<int>(view.snapshot.guilds.size())) {
                            const auto& g = view.snapshot.guilds[static_cast<size_t>(view.selectedGuildIdx - 1)];
                            ipcClient.sendCommand(ipc::makeCmdSelectGuild(g.id));
                            view.activePane = UiPane::Channels;
                        }
                    } else if (view.activePane == UiPane::Channels &&
                               view.selectedChannelIdx >= 0 &&
                               view.selectedChannelIdx < static_cast<int>(view.snapshot.channels.size())) {
                        view.bannerError.clear();
                        const auto& ch = view.snapshot.channels[static_cast<size_t>(view.selectedChannelIdx)];
                        if (ch.isVoiceLike()) {
                            ipcClient.sendCommand(ipc::makeCmdJoinVoice(view.snapshot.activeGuildId, ch.id));
                        } else {
                            ipcClient.sendCommand(ipc::makeCmdSelectChannel(view.snapshot.activeGuildId, ch.id));
                            view.activePane = UiPane::Messages;
                        }
                    } else if (view.activePane == UiPane::Messages && !view.snapshot.activeChannelId.empty()) {
                        imeTarget = ImeTarget::ChatMessage;
                        ime.open(sys.userId(),
                                 view.uiSpanish ? "PSCordia - Enviar mensaje" : "PSCordia - Send Message",
                                 view.uiSpanish ? "Escribe tu mensaje..." : "Type your message...",
                                 "", 500);
                    }
                }
            }
        }

        // LED del DualShock 4 según estado de voz
        if (view.snapshot.micMuted) {
            pad.setLightBar(242, 63, 67);
        } else if (view.snapshot.voiceStatus == VoiceStatus::Connected) {
            pad.setLightBar(35, 165, 90);
        } else {
            pad.setLightBar(88, 101, 242);
        }

        ui.render(view, &avatarCache, &chatImageCache);
        const uint64_t frameElapsed = SDL_GetTicks64() - frameStartMs;
        if (frameElapsed < 14) {
            SDL_Delay(static_cast<Uint32>(14 - frameElapsed));
        }
    }

    // Al cerrar la UI, liberar PRIMERO el relay de audio para que PSCD00002 retome AudioOut
    // sin esperar a descargas curl pendientes (AUDIO-01 / IMG-6).
    audioClient.setActive(false, nullptr);
    fgAudio.shutdown();
    remoteAuth.stop();
    cancelInstall.store(true, std::memory_order_release);
    if (installThread.joinable()) {
        installThread.join();
    }
    chatImageCache.shutdown();
    avatarCache.shutdown();
    videoClient.setActive(false);
    ipcClient.disconnect();
    embeddedDaemon.stop();
    ui.shutdown();
    pad.shutdown();
    sys.exitApp();
}
