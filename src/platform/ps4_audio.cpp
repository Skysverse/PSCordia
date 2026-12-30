#include "pscordia/platform/ps4_audio.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/platform/orbis_audio_in_abi.h"
#include "pscordia/platform/orbis_audio_out_abi.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <thread>
#include <vector>

#ifdef __PS4__
#include <orbis/libkernel.h>
#endif

namespace pscordia {

namespace {

uint64_t nowAudioUs() {
#ifdef __PS4__
    struct timespec ts {};
    if (clock_gettime(4 /* FreeBSD/Orbis CLOCK_MONOTONIC */, &ts) == 0) {
        return static_cast<uint64_t>(ts.tv_sec) * 1000000ULL +
               static_cast<uint64_t>(ts.tv_nsec / 1000L);
    }
#endif
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

#ifdef __PS4__
struct DynamicAudioApi {
    using AudioOutInitFn = int32_t (*)(void);
    using AudioOutOpenFn = int32_t (*)(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t);
    using AudioOutSetVolFn = int32_t (*)(int32_t, int32_t, int32_t*);
    using AudioOutOutputFn = int32_t (*)(int32_t, const void*);
    using AudioOutCloseFn = int32_t (*)(int32_t);
    using AudioOutGetPortStateFn = int32_t (*)(int32_t, void*);

    using AudioInInitFn = int32_t (*)(void);
    using AudioInOpenFn = int32_t (*)(int32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    using AudioInInputFn = int32_t (*)(int32_t, void*);
    using AudioInCloseFn = int32_t (*)(int32_t);

    AudioOutInitFn outInit = nullptr;
    AudioOutOpenFn outOpen = nullptr;
    AudioOutSetVolFn outSetVolume = nullptr;
    AudioOutOutputFn outOutput = nullptr;
    AudioOutCloseFn outClose = nullptr;
    AudioOutGetPortStateFn outGetPortState = nullptr;

    AudioInInitFn inInit = nullptr;
    AudioInOpenFn inOpen = nullptr;
    AudioInInputFn inInput = nullptr;
    AudioInCloseFn inClose = nullptr;

    bool loadedOut = false;
    bool loadedIn = false;

#if defined(PSCORDIA_STATIC_ORBIS_AUDIO) && (PSCORDIA_STATIC_ORBIS_AUDIO == 1)
    static int32_t staticOutInit() {
        return sceAudioOutInit();
    }
    static int32_t staticOutOpen(int32_t userId, int32_t portType, int32_t index, uint32_t len, uint32_t freq, uint32_t param) {
        return sceAudioOutOpen(userId, portType, index, len, freq, param);
    }
    static int32_t staticOutSetVolume(int32_t handle, int32_t flag, int32_t* vol) {
        return sceAudioOutSetVolume(handle, flag, vol);
    }
    static int32_t staticOutOutput(int32_t handle, const void* ptr) {
        return sceAudioOutOutput(handle, ptr);
    }
    static int32_t staticOutClose(int32_t handle) {
        return sceAudioOutClose(handle);
    }
    static int32_t staticOutGetPortState(int32_t handle, void* ptr) {
        return sceAudioOutGetPortState(handle, ptr);
    }
    static int32_t staticInInit() {
        return sceAudioInInit();
    }
    static int32_t staticInOpen(int32_t userId, uint32_t type, uint32_t index, uint32_t len, uint32_t freq, uint32_t param) {
        return sceAudioInOpen(userId, type, index, len, freq, param);
    }
    static int32_t staticInInput(int32_t handle, void* ptr) {
        return sceAudioInInput(handle, ptr);
    }
    static int32_t staticInClose(int32_t handle) {
        return sceAudioInClose(handle);
    }

    void ensureLoaded(bool needMic) {
        if (!loadedOut) {
            outInit = &staticOutInit;
            outOpen = &staticOutOpen;
            outSetVolume = &staticOutSetVolume;
            outOutput = &staticOutOutput;
            outClose = &staticOutClose;
            outGetPortState = &staticOutGetPortState;
            loadedOut = true;
            PSC_LOG_INFO("AUD", "Using statically linked libSceAudioOut imports");
        }
        if (needMic && !loadedIn) {
            inInit = &staticInInit;
            inOpen = &staticInOpen;
            inInput = &staticInInput;
            inClose = &staticInClose;
            loadedIn = true;
            PSC_LOG_INFO("AUD", "Using statically linked libSceAudioIn imports");
        }
    }
#else
    void ensureLoaded(bool needMic) {
        const char* sb = sceKernelGetFsSandboxRandomWord();

        if (!loadedOut) {
            std::vector<std::string> outPaths;
            if (sb && sb[0] != '\0') {
                outPaths.push_back(std::string("/") + sb + "/common/lib/libSceAudioOut.sprx");
            }
            outPaths.push_back("/system/common/lib/libSceAudioOut.sprx");
            outPaths.push_back("libSceAudioOut.sprx");

            int32_t outMod = -1;
            for (const auto& p : outPaths) {
                const int32_t rc = static_cast<int32_t>(
                    sceKernelLoadStartModule(p.c_str(), 0, nullptr, 0, nullptr, nullptr));
                if (rc >= 0) {
                    outMod = rc;
                    break;
                }
            }
            if (outMod >= 0) {
                auto resolveOut = [&](const char* sym) -> void* {
                    void* p = nullptr;
                    sceKernelDlsym(outMod, sym, &p);
                    return p;
                };
                outInit = reinterpret_cast<AudioOutInitFn>(resolveOut("sceAudioOutInit"));
                outOpen = reinterpret_cast<AudioOutOpenFn>(resolveOut("sceAudioOutOpen"));
                outSetVolume = reinterpret_cast<AudioOutSetVolFn>(resolveOut("sceAudioOutSetVolume"));
                outOutput = reinterpret_cast<AudioOutOutputFn>(resolveOut("sceAudioOutOutput"));
                outClose = reinterpret_cast<AudioOutCloseFn>(resolveOut("sceAudioOutClose"));
                outGetPortState = reinterpret_cast<AudioOutGetPortStateFn>(resolveOut("sceAudioOutGetPortState"));
                loadedOut = (outInit && outOpen && outSetVolume && outOutput && outClose);
                PSC_LOG_INFO("AUD", std::string("libSceAudioOut.sprx mod=") + std::to_string(outMod) +
                             " resolved=" + (loadedOut ? "1" : "0"));
            } else {
                PSC_LOG_WARN("AUD", "libSceAudioOut.sprx load failed");
            }
        }

        if (needMic && !loadedIn) {
            std::vector<std::string> inPaths;
            if (sb && sb[0] != '\0') {
                inPaths.push_back(std::string("/") + sb + "/common/lib/libSceAudioIn.sprx");
            }
            inPaths.push_back("/system/common/lib/libSceAudioIn.sprx");
            inPaths.push_back("libSceAudioIn.sprx");

            int32_t inMod = -1;
            for (const auto& p : inPaths) {
                const int32_t rc = static_cast<int32_t>(
                    sceKernelLoadStartModule(p.c_str(), 0, nullptr, 0, nullptr, nullptr));
                if (rc >= 0) {
                    inMod = rc;
                    break;
                }
            }
            if (inMod >= 0) {
                auto resolveIn = [&](const char* sym) -> void* {
                    void* p = nullptr;
                    sceKernelDlsym(inMod, sym, &p);
                    return p;
                };
                inInit = reinterpret_cast<AudioInInitFn>(resolveIn("sceAudioInInit"));
                inOpen = reinterpret_cast<AudioInOpenFn>(resolveIn("sceAudioInOpen"));
                inInput = reinterpret_cast<AudioInInputFn>(resolveIn("sceAudioInInput"));
                inClose = reinterpret_cast<AudioInCloseFn>(resolveIn("sceAudioInClose"));
                loadedIn = (inInit && inOpen && inInput && inClose);
                PSC_LOG_INFO("AUD", std::string("libSceAudioIn.sprx mod=") + std::to_string(inMod) +
                             " resolved=" + (loadedIn ? "1" : "0"));
            } else {
                PSC_LOG_WARN("AUD", "libSceAudioIn.sprx load failed");
            }
        }
    }
#endif
};

DynamicAudioApi gAudioApi;
#endif

}  // namespace

Ps4Audio::Ps4Audio()
    : micRing_(std::make_unique<SpscRingBuffer<int16_t, 16384>>()),
      playbackRing_(std::make_unique<SpscRingBuffer<int16_t, 32768>>()),
      streamPlaybackRing_(std::make_unique<SpscRingBuffer<int16_t, 32768>>()) {}

Ps4Audio::~Ps4Audio() {
    shutdown();
}

bool Ps4Audio::init(int32_t userId,
                    const AudioConfig& cfg,
                    bool enableMicCapture,
                    bool isBackgroundDaemon) {
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }

    std::unique_lock<std::shared_mutex> ringLock(ringLifecycleMutex_);
    userId_ = userId;
    isBackgroundDaemon_ = isBackgroundDaemon;
    micCaptureEnabled_ = enableMicCapture;
    outGrainSamples_ = kHwGrainSamples;
    setGainAndVolume(cfg.inputGain, cfg.outputVolume);
    muted_.store(cfg.startMuted, std::memory_order_relaxed);
    prevMicSample_ = 0;
    micDcPrevIn_ = 0.0f;
    micDcPrevOut_ = 0.0f;
    lastOutL_ = 0;
    lastOutR_ = 0;
    outHealth_.store(OutputHealth::Pending, std::memory_order_release);
    playbackLiveness_.store(0, std::memory_order_relaxed);
    playbackProgress_.store(0, std::memory_order_relaxed);
    playbackFramesPlayed_.store(0, std::memory_order_relaxed);
    const int32_t autoReqPort = isBackgroundDaemon
        ? static_cast<int32_t>(AudioOutPortPreference::Bgm)
        : static_cast<int32_t>(AudioOutPortPreference::Voice);
    requestedPortType_.store(autoReqPort, std::memory_order_relaxed);
    activePortType_.store(-1, std::memory_order_relaxed);
    activeUserId_.store(0, std::memory_order_relaxed);
    lastVolRc_.store(0, std::memory_order_relaxed);
    lastOutRc_.store(0, std::memory_order_relaxed);
    lastStateOutput_.store(0, std::memory_order_relaxed);
    lastStateChannels_.store(0, std::memory_order_relaxed);
    lastStateVolume_.store(0, std::memory_order_relaxed);
    lastPeak_.store(0, std::memory_order_relaxed);
    voiceGrainCount_.store(0, std::memory_order_relaxed);
    micRing_->clear();
    playbackRing_->clear();
    streamPlaybackRing_->clear();

#ifdef __PS4__
    gAudioApi.ensureLoaded(enableMicCapture);

    if (gAudioApi.loadedOut) {
        const int32_t outInitRc = gAudioApi.outInit();
        {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "sceAudioOutInit rc=0x%08X", static_cast<unsigned>(outInitRc));
            PSC_LOG_INFO("AUD", buf);
        }

        constexpr int32_t kSystemUserId = 0xFF;
        auto preferredUserForPort = [&](int32_t portType) -> int32_t {
            if (portType == static_cast<int32_t>(AudioOutPortPreference::Main) ||
                portType == static_cast<int32_t>(AudioOutPortPreference::Bgm) ||
                portType == static_cast<int32_t>(AudioOutPortPreference::Aux)) {
                return kSystemUserId;
            }
            return userId_;
        };

        auto tryOpenAudioPort = [&](int32_t targetUserId, int32_t portType, bool allowUnrouted) -> bool {
            constexpr uint32_t kMixToMainAttr = 0x00020000u;
            const std::array<uint32_t, 2> grainLengths =
                (portType == static_cast<int32_t>(AudioOutPortPreference::Voice))
                    ? std::array<uint32_t, 2>{ 512u, 256u }
                    : std::array<uint32_t, 2>{ 256u, 512u };

            int32_t h = -1;
            uint32_t chosenParam = PS4_AUDIO_OUT_PARAM_FORMAT_S16_STEREO;
            uint32_t chosenGrain = kHwGrainSamples;

            // Retry singleton BGM (1) briefly on PORT_FULL (0x80260005) before falling back.
            const int maxOpenAttempts = (portType == static_cast<int32_t>(AudioOutPortPreference::Bgm)) ? 4 : 1;
            for (int attempt = 0; attempt < maxOpenAttempts; ++attempt) {
                if (attempt > 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(60));
                }
                for (uint32_t grainLen : grainLengths) {
                    if (portType == static_cast<int32_t>(AudioOutPortPreference::Personal)) {
                        chosenParam = PS4_AUDIO_OUT_PARAM_FORMAT_S16_STEREO | kMixToMainAttr;
                        h = gAudioApi.outOpen(targetUserId, portType, 0, grainLen, kSampleRate, chosenParam);
                        if (h < 0) {
                            chosenParam = PS4_AUDIO_OUT_PARAM_FORMAT_S16_STEREO;
                            h = gAudioApi.outOpen(targetUserId, portType, 0, grainLen, kSampleRate, chosenParam);
                        }
                    } else {
                        chosenParam = PS4_AUDIO_OUT_PARAM_FORMAT_S16_STEREO;
                        h = gAudioApi.outOpen(targetUserId, portType, 0, grainLen, kSampleRate, chosenParam);
                    }
                    if (h >= 0) {
                        chosenGrain = grainLen;
                        break;
                    }
                }
                if (h >= 0 || static_cast<uint32_t>(h) != 0x80260005u) {
                    break;
                }
            }

            if (h < 0) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "sceAudioOutOpen(user=0x%X port=%d) failed: 0x%08X",
                              static_cast<unsigned>(targetUserId), portType, static_cast<unsigned>(h));
                PSC_LOG_WARN("AUD", buf);
                return false;
            }

            int32_t vols[8] = { 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768 };
            const int32_t volRc = gAudioApi.outSetVolume(h, 0x3, vols);

            uint16_t stateOutput = 0;
            uint8_t stateCh = 0;
            int16_t stateVol = 0;
            int32_t stateRc = -1;
            if (gAudioApi.outGetPortState) {
                alignas(8) uint8_t rawSt[64] {};
                stateRc = gAudioApi.outGetPortState(h, rawSt);
                if (stateRc >= 0) {
                    std::memcpy(&stateOutput, rawSt + 0, sizeof(stateOutput));
                    std::memcpy(&stateCh, rawSt + 2, sizeof(stateCh));
                    std::memcpy(&stateVol, rawSt + 4, sizeof(stateVol));
                }
            }

            const bool isHeadsetPort =
                (portType == static_cast<int32_t>(AudioOutPortPreference::Voice) ||
                 portType == static_cast<int32_t>(AudioOutPortPreference::Personal));
            if (!allowUnrouted && isHeadsetPort && stateRc >= 0 && stateOutput == 0) {
                char buf[160];
                std::snprintf(
                    buf,
                    sizeof(buf),
                    "AudioOut port=%d user=0x%X opened unrouted (stateOut=0); closing to try fallback",
                    portType,
                    static_cast<unsigned>(targetUserId));
                PSC_LOG_WARN("AUD", buf);
                gAudioApi.outClose(h);
                return false;
            }

            outHandle_ = h;
            outGrainSamples_ = static_cast<int>(chosenGrain);
            activePortType_.store(portType, std::memory_order_relaxed);
            activeUserId_.store(targetUserId, std::memory_order_relaxed);
            lastVolRc_.store(volRc, std::memory_order_relaxed);
            lastStateOutput_.store(stateOutput, std::memory_order_relaxed);
            lastStateChannels_.store(stateCh, std::memory_order_relaxed);
            lastStateVolume_.store(stateVol, std::memory_order_relaxed);
            spkOpen_.store(true);

            char buf[260];
            std::snprintf(
                buf,
                sizeof(buf),
                "libSceAudioOut opened (reqPort=%d port=%d grain=%u h=0x%08X u=0x%X param=0x%X volRc=0x%X stOut=0x%X ch=%u stVol=%d bg=%d)",
                requestedPortType_.load(std::memory_order_relaxed),
                portType,
                static_cast<unsigned>(chosenGrain),
                static_cast<unsigned>(outHandle_),
                static_cast<unsigned>(targetUserId),
                static_cast<unsigned>(chosenParam),
                static_cast<unsigned>(volRc),
                static_cast<unsigned>(stateOutput),
                static_cast<unsigned>(stateCh),
                static_cast<int>(stateVol),
                isBackgroundDaemon ? 1 : 0);
            PSC_LOG_INFO("AUD", buf);
            return true;
        };

        struct PortCandidate {
            int32_t userId;
            int32_t portType;
            bool skip;
        };
        // Unified automatic audio routing:
        // - Background daemon (PSCD00002) always claims BGM (1) first for XMB continuity.
        // - Foreground UI / embedded mode NEVER opens BGM (1) so it cannot steal PSCD00002's singleton slot.
        const std::array<PortCandidate, 5> bgCandidates {{
            { kSystemUserId, static_cast<int32_t>(AudioOutPortPreference::Bgm), false },
            { kSystemUserId, static_cast<int32_t>(AudioOutPortPreference::Main), false },
            { userId_, static_cast<int32_t>(AudioOutPortPreference::Voice), false },
            { kSystemUserId, static_cast<int32_t>(AudioOutPortPreference::Aux), false },
            { userId_, static_cast<int32_t>(AudioOutPortPreference::Personal), false }
        }};
        const std::array<PortCandidate, 5> fgCandidates {{
            { userId_, static_cast<int32_t>(AudioOutPortPreference::Voice), false },
            { kSystemUserId, static_cast<int32_t>(AudioOutPortPreference::Main), false },
            { userId_, static_cast<int32_t>(AudioOutPortPreference::Personal), false },
            { kSystemUserId, static_cast<int32_t>(AudioOutPortPreference::Aux), false },
            { kSystemUserId, static_cast<int32_t>(AudioOutPortPreference::Main), true }
        }};
        const auto& candidates = isBackgroundDaemon ? bgCandidates : fgCandidates;

        for (size_t i = 0; i < candidates.size(); ++i) {
            if (candidates[i].skip) {
                continue;
            }
            bool duplicate = false;
            for (size_t j = 0; j < i; ++j) {
                if (candidates[j].skip) {
                    continue;
                }
                if (candidates[j].userId == candidates[i].userId &&
                    candidates[j].portType == candidates[i].portType) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            if (tryOpenAudioPort(candidates[i].userId, candidates[i].portType, false)) {
                break;
            }
        }

        if (outHandle_ < 0) {
            const int32_t fallbackPort = isBackgroundDaemon
                ? static_cast<int32_t>(AudioOutPortPreference::Main)
                : static_cast<int32_t>(AudioOutPortPreference::Voice);
            tryOpenAudioPort(preferredUserForPort(fallbackPort), fallbackPort, true);
        }
        if (outHandle_ < 0) {
            PSC_LOG_WARN("AUD", "All sceAudioOutOpen attempts failed");
        }
    }

    if (enableMicCapture && gAudioApi.loadedIn) {
        const int32_t inInitRc = gAudioApi.inInit();
        {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "sceAudioInInit rc=0x%08X", static_cast<unsigned>(inInitRc));
            PSC_LOG_INFO("AUD", buf);
        }
        inSampleRate_ = 16000;
        inHandle_ = gAudioApi.inOpen(userId_, PS4_AUDIO_IN_PORT_TYPE_VOICE, 0, kHwGrainSamples, 16000, 0);
        if (inHandle_ < 0) {
            inSampleRate_ = kSampleRate;
            inHandle_ = gAudioApi.inOpen(userId_, 1u /* GENERAL */, 0, kHwGrainSamples, kSampleRate, 0);
        }
        if (inHandle_ >= 0) {
            micOpen_.store(true);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "libSceAudioIn opened (%uHz mono, handle=%d)",
                          static_cast<unsigned>(inSampleRate_), inHandle_);
            PSC_LOG_INFO("AUD", buf);
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "sceAudioInOpen failed: 0x%08X", static_cast<unsigned>(inHandle_));
            PSC_LOG_WARN("AUD", buf);
        }
    }
#endif

#ifdef __PS4__
    // Stay Pending until the first real sceAudioOutOutput succeeds; Failed if no handle opened (A1).
    outHealth_.store(outHandle_ >= 0 ? OutputHealth::Pending : OutputHealth::Failed, std::memory_order_release);
#else
    outHealth_.store(OutputHealth::Pending, std::memory_order_release);
#endif
    running_.store(true, std::memory_order_release);
    bool capStarted = false;
    if (enableMicCapture) {
        capStarted = captureThread_.start([this]() { captureLoop(); }, 256u * 1024u);
    }
    const bool pbStarted = playbackThread_.start([this]() { playbackLoop(); }, 256u * 1024u);
    if (!pbStarted) {
        // Roll back opened ports & capture thread when playback thread fails (A1).
        running_.store(false, std::memory_order_release);
        outHealth_.store(OutputHealth::Failed, std::memory_order_release);
        if (capStarted && captureThread_.joinable()) {
            captureThread_.join();
        }
#ifdef __PS4__
        if (inHandle_ >= 0 && gAudioApi.inClose) {
            gAudioApi.inClose(inHandle_);
            inHandle_ = -1;
        }
        if (outHandle_ >= 0 && gAudioApi.outClose) {
            gAudioApi.outClose(outHandle_);
            outHandle_ = -1;
        }
#endif
        micOpen_.store(false, std::memory_order_relaxed);
        spkOpen_.store(false, std::memory_order_relaxed);
        PSC_LOG_ERROR("AUD", "Playback thread failed to start; rolled back audio handles");
        return false;
    }
    char threadBuf[96];
    std::snprintf(threadBuf, sizeof(threadBuf), "Audio threads started: capture=%d playback=%d",
                  capStarted ? 1 : 0, pbStarted ? 1 : 0);
    PSC_LOG_INFO("AUD", threadBuf);
    return true;
}

void Ps4Audio::shutdown() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    outHealth_.store(OutputHealth::Pending, std::memory_order_release);

    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    if (playbackThread_.joinable()) {
        playbackThread_.join();
    }

    // Drain any external ring reader/writer without holding ringLifecycleMutex_ during join().
    std::unique_lock<std::shared_mutex> ringLock(ringLifecycleMutex_);
    micRing_->clear();
    playbackRing_->clear();
    streamPlaybackRing_->clear();

#ifdef __PS4__
    if (inHandle_ >= 0 && gAudioApi.inClose) {
        gAudioApi.inClose(inHandle_);
        inHandle_ = -1;
    }
    if (outHandle_ >= 0 && gAudioApi.outClose) {
        gAudioApi.outClose(outHandle_);
        outHandle_ = -1;
    }
#endif
    micOpen_.store(false);
    spkOpen_.store(false);
}

bool Ps4Audio::readMicFrame48kMono(int16_t* dst960) {
    if (!dst960 || !running_.load(std::memory_order_acquire)) {
        return false;
    }
    std::shared_lock<std::shared_mutex> ringLock(ringLifecycleMutex_);
    if (!running_.load(std::memory_order_relaxed)) {
        return false;
    }
    constexpr size_t kMaxMicBacklog = static_cast<size_t>(kOpusFrameSamples) * 2u;
    const size_t avail = micRing_->availableRead();
    if (avail > kMaxMicBacklog) {
        micRing_->discard(avail - static_cast<size_t>(kOpusFrameSamples));
    }
    if (micRing_->availableRead() < static_cast<size_t>(kOpusFrameSamples)) {
        return false;
    }
    micRing_->pop(dst960, kOpusFrameSamples);
    return true;
}

bool Ps4Audio::writePlaybackFrame48kStereo(const int16_t* src960Stereo) {
    if (!src960Stereo || !running_.load(std::memory_order_acquire)) {
        return false;
    }
    std::shared_lock<std::shared_mutex> ringLock(ringLifecycleMutex_);
    if (!running_.load(std::memory_order_relaxed)) {
        return false;
    }
    constexpr size_t stereoSamples = static_cast<size_t>(kOpusFrameSamples) * 2;
    return playbackRing_->push(src960Stereo, stereoSamples) == stereoSamples;
}

bool Ps4Audio::writeStreamPlaybackFrame48kStereo(const int16_t* src960Stereo) {
    if (!src960Stereo || !running_.load(std::memory_order_acquire)) {
        return false;
    }
    std::shared_lock<std::shared_mutex> ringLock(ringLifecycleMutex_);
    if (!running_.load(std::memory_order_relaxed)) {
        return false;
    }
    constexpr size_t stereoSamples = static_cast<size_t>(kOpusFrameSamples) * 2;
    return streamPlaybackRing_->push(src960Stereo, stereoSamples) == stereoSamples;
}

bool Ps4Audio::writeRawStereoSamples(const int16_t* srcStereo, size_t stereoSampleCount) {
    if (!srcStereo || stereoSampleCount == 0 || !running_.load(std::memory_order_acquire)) {
        return false;
    }
    std::shared_lock<std::shared_mutex> ringLock(ringLifecycleMutex_);
    if (!running_.load(std::memory_order_relaxed)) {
        return false;
    }
    return playbackRing_->push(srcStereo, stereoSampleCount) == stereoSampleCount;
}

void Ps4Audio::setExternalPlaybackSink(ExternalPlaybackSink sink) {
    std::lock_guard<std::mutex> lock(sinkMutex_);
    externalSink_ = std::move(sink);
}

void Ps4Audio::playTestTone() {
    testToneSamplesRemaining_.store(kSampleRate / 4, std::memory_order_release);
    PSC_LOG_INFO("AUD", "Triggered PS4 audio test chime: " + diagnosticStatus());
}

void Ps4Audio::setGainAndVolume(float inputGain, float outputVolume) {
    const float clampedGain = std::max(0.0f, std::min(4.0f, inputGain));
    const float clampedVol = std::max(0.0f, std::min(4.0f, outputVolume));
    inputGain_.store(clampedGain, std::memory_order_relaxed);
    outputVolume_.store(clampedVol, std::memory_order_relaxed);
}

std::string Ps4Audio::diagnosticStatus() const {
    std::lock_guard<std::mutex> lk(diagMutex_);
    return diagSnapshot_;
}

void Ps4Audio::setMuted(bool muted) {
    muted_.store(muted, std::memory_order_relaxed);
    if (muted) {
        micRms_.store(0.0f, std::memory_order_relaxed);
    }
}

void Ps4Audio::captureLoop() {
    int16_t grain[kHwGrainSamples] {};

    while (running_.load(std::memory_order_relaxed)) {
#ifdef __PS4__
        if (inHandle_ >= 0 && gAudioApi.inInput) {
            const int32_t rc = gAudioApi.inInput(inHandle_, grain);
            if (rc < 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
        } else {
            std::memset(grain, 0, sizeof(grain));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
#else
        std::memset(grain, 0, sizeof(grain));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif

        if (muted_.load(std::memory_order_relaxed)) {
            std::memset(grain, 0, sizeof(grain));
            micDcPrevIn_ = 0.0f;
            micDcPrevOut_ = 0.0f;
            micRms_.store(0.0f, std::memory_order_relaxed);
        } else {
            const float gain = inputGain_.load(std::memory_order_relaxed);
            double sumSq = 0.0;
            for (int i = 0; i < kHwGrainSamples; ++i) {
                const float x = static_cast<float>(grain[i]);
                const float y = x - micDcPrevIn_ + 0.995f * micDcPrevOut_;
                micDcPrevIn_ = x;
                micDcPrevOut_ = y;
                float s = std::max(-32768.0f, std::min(32767.0f, y * gain));
                grain[i] = static_cast<int16_t>(s);
                const float norm = s / 32768.0f;
                sumSq += static_cast<double>(norm) * static_cast<double>(norm);
            }
            const float rms = static_cast<float>(std::sqrt(sumSq / kHwGrainSamples));
            micRms_.store(rms, std::memory_order_relaxed);
        }

        if (inSampleRate_ == 16000) {
            int16_t up48k[kHwGrainSamples * 3];
            int32_t prev = prevMicSample_;
            for (int i = 0; i < kHwGrainSamples; ++i) {
                const int32_t cur = grain[i];
                up48k[i * 3 + 0] = static_cast<int16_t>((prev * 2 + cur) / 3);
                up48k[i * 3 + 1] = static_cast<int16_t>((prev + cur * 2) / 3);
                up48k[i * 3 + 2] = static_cast<int16_t>(cur);
                prev = cur;
            }
            prevMicSample_ = grain[kHwGrainSamples - 1];
            micRing_->push(up48k, static_cast<size_t>(kHwGrainSamples) * 3u);
        } else {
            micRing_->push(grain, kHwGrainSamples);
        }
    }
}

void Ps4Audio::playbackLoop() {
    alignas(64) int16_t grainBufs[2][kMaxHwGrainSamples * 2] {};
    alignas(64) int16_t streamStereo[kMaxHwGrainSamples * 2] {};
    int bufIdx = 0;

    const int grainFrames = std::max(kHwGrainSamples, std::min(kMaxHwGrainSamples, outGrainSamples_));
    const size_t stereoCount = static_cast<size_t>(grainFrames) * 2u;

    uint64_t voiceGrains = 0;
    uint64_t emptyGrains = 0;
    int32_t lastOutRc = 0;
    uint32_t consecutiveOutErrs = 0;
    int32_t periodMaxPeak = 0;
    uint32_t silentStreak = 0;
    uint64_t pacingAnchorUs = 0;
    uint64_t pacedFrames = 0;
    bool prevUsedExternalSink = false;
    bool applyResumeFade = false;
    bool logNextHwResume = false;
    uint64_t nextDiagUpdateUs = 0;
    uint64_t nextReopenUs = 0;
    uint32_t reopenBackoffMs = 500u;

    auto publishDiagSnapshot = [&](bool queryPortState) {
#ifdef __PS4__
        if (queryPortState && outHandle_ >= 0 && gAudioApi.outGetPortState) {
            alignas(8) uint8_t rawSt[64] {};
            if (gAudioApi.outGetPortState(outHandle_, rawSt) >= 0) {
                uint16_t stateOutput = 0;
                uint8_t stateCh = 0;
                int16_t stateVol = 0;
                std::memcpy(&stateOutput, rawSt + 0, sizeof(stateOutput));
                std::memcpy(&stateCh, rawSt + 2, sizeof(stateCh));
                std::memcpy(&stateVol, rawSt + 4, sizeof(stateVol));
                lastStateOutput_.store(stateOutput, std::memory_order_relaxed);
                lastStateChannels_.store(stateCh, std::memory_order_relaxed);
                lastStateVolume_.store(stateVol, std::memory_order_relaxed);
            }
        }
        char buf[224];
        std::snprintf(
            buf,
            sizeof(buf),
            "req=%d act=%d g=%d h=0x%08X u=0x%X stOut=0x%X ch=%u stVol=%d outRc=0x%08X pk=%d cnt=%llu",
            requestedPortType_.load(std::memory_order_relaxed),
            activePortType_.load(std::memory_order_relaxed),
            outGrainSamples_,
            static_cast<unsigned>(outHandle_),
            static_cast<unsigned>(activeUserId_.load(std::memory_order_relaxed)),
            static_cast<unsigned>(lastStateOutput_.load(std::memory_order_relaxed)),
            static_cast<unsigned>(lastStateChannels_.load(std::memory_order_relaxed)),
            static_cast<int>(lastStateVolume_.load(std::memory_order_relaxed)),
            static_cast<unsigned>(lastOutRc_.load(std::memory_order_relaxed)),
            lastPeak_.load(std::memory_order_relaxed),
            static_cast<unsigned long long>(voiceGrainCount_.load(std::memory_order_relaxed)));
        std::lock_guard<std::mutex> lk(diagMutex_);
        diagSnapshot_ = buf;
#else
        (void)queryPortState;
        std::lock_guard<std::mutex> lk(diagMutex_);
        diagSnapshot_ = "host-stub";
#endif
    };

#ifdef __PS4__
    // Prime one silent grain on PS4 so playbackProgress_ and outHealth_ reflect real Output() status (A1).
    if (outHandle_ >= 0 && gAudioApi.outOutput) {
        const int32_t primeRc = gAudioApi.outOutput(outHandle_, grainBufs[0]);
        lastOutRc_.store(primeRc, std::memory_order_relaxed);
        if (primeRc >= 0) {
            outHealth_.store(OutputHealth::Healthy, std::memory_order_release);
            playbackProgress_.fetch_add(1, std::memory_order_relaxed);
        } else {
            outHealth_.store(OutputHealth::Failed, std::memory_order_release);
        }
    } else {
        outHealth_.store(OutputHealth::Failed, std::memory_order_release);
    }
#endif
    publishDiagSnapshot(true);

    {
        char buf[112];
        std::snprintf(buf, sizeof(buf), "playbackLoop entered (outHandle=0x%08X grain=%d)",
                      static_cast<unsigned>(outHandle_), grainFrames);
        PSC_LOG_INFO("AUD", buf);
    }

    while (running_.load(std::memory_order_relaxed)) {
        playbackLiveness_.fetch_add(1, std::memory_order_relaxed);
        int16_t* grainStereo = grainBufs[bufIdx];
        constexpr size_t kMaxPlayBacklog = static_cast<size_t>(kOpusFrameSamples) * 2u * 3u;
        constexpr size_t kTargetPlayBacklog = static_cast<size_t>(kOpusFrameSamples) * 2u * 1u;
        const float outVol = outputVolume_.load(std::memory_order_relaxed);
        const size_t avail = playbackRing_->availableRead();
        if (avail > kMaxPlayBacklog) {
            playbackRing_->discard(avail - kTargetPlayBacklog);
        }

        const size_t streamAvail = streamPlaybackRing_->availableRead();
        if (streamAvail > kMaxPlayBacklog) {
            streamPlaybackRing_->discard(streamAvail - kTargetPlayBacklog);
        }

        bool hasVoice = false;
        if (playbackRing_->availableRead() >= stereoCount) {
            playbackRing_->pop(grainStereo, stereoCount);
            if (outVol != 1.0f) {
                for (size_t i = 0; i < stereoCount; ++i) {
                    float s = static_cast<float>(grainStereo[i]) * outVol;
                    grainStereo[i] = static_cast<int16_t>(std::max(-32768.0f, std::min(32767.0f, s)));
                }
            }
            hasVoice = true;
        } else {
            std::memset(grainStereo, 0, stereoCount * sizeof(int16_t));
        }

        bool hasStream = false;
        if (streamPlaybackRing_->availableRead() >= stereoCount) {
            streamPlaybackRing_->pop(streamStereo, stereoCount);
            for (size_t i = 0; i < stereoCount; ++i) {
                float ss = static_cast<float>(streamStereo[i]);
                if (outVol != 1.0f) {
                    ss *= outVol;
                }
                const int32_t mixed = static_cast<int32_t>(grainStereo[i]) + static_cast<int32_t>(ss);
                grainStereo[i] = static_cast<int16_t>(std::max<int32_t>(-32768, std::min<int32_t>(32767, mixed)));
            }
            hasStream = true;
        }

        if (hasVoice || hasStream) {
            lastOutL_ = grainStereo[stereoCount - 2];
            lastOutR_ = grainStereo[stereoCount - 1];
        } else {
            if (lastOutL_ != 0 || lastOutR_ != 0) {
                constexpr int kRampFrames = 32;
                const int rampFrames = std::min(kRampFrames, grainFrames);
                for (int i = 0; i < rampFrames; ++i) {
                    const float gain = static_cast<float>(rampFrames - 1 - i) / static_cast<float>(rampFrames);
                    grainStereo[i * 2 + 0] = static_cast<int16_t>(static_cast<float>(lastOutL_) * gain);
                    grainStereo[i * 2 + 1] = static_cast<int16_t>(static_cast<float>(lastOutR_) * gain);
                }
                if (rampFrames < grainFrames) {
                    std::memset(grainStereo + rampFrames * 2, 0,
                                static_cast<size_t>(grainFrames - rampFrames) * 2u * sizeof(int16_t));
                }
                lastOutL_ = 0;
                lastOutR_ = 0;
            } else {
                std::memset(grainStereo, 0, stereoCount * sizeof(int16_t));
            }
        }

        int toneRem = testToneSamplesRemaining_.load(std::memory_order_acquire);
        if (toneRem > 0) {
            constexpr int kTotalTone = kSampleRate / 4;
            constexpr double kTwoPi = 6.283185307179586;
            if (toneRem == kTotalTone) {
                testToneSamplePos_ = 0;
            }
            const int take = std::min(toneRem, grainFrames);
            for (int i = 0; i < take; ++i, ++testToneSamplePos_) {
                const double freq = (testToneSamplePos_ < (kTotalTone / 2)) ? 587.33 : 880.0;
                double env = 1.0;
                if (testToneSamplePos_ < 480) {
                    env = static_cast<double>(testToneSamplePos_) / 480.0;
                } else if (testToneSamplePos_ > kTotalTone - 1440) {
                    env = static_cast<double>(kTotalTone - testToneSamplePos_) / 1440.0;
                }
                const double s = std::sin(kTwoPi * freq * static_cast<double>(testToneSamplePos_) / static_cast<double>(kSampleRate));
                const int32_t tonePcm = static_cast<int32_t>(s * env * 9500.0);
                const int32_t l = std::max<int32_t>(-32768, std::min<int32_t>(32767, static_cast<int32_t>(grainStereo[i * 2 + 0]) + tonePcm));
                const int32_t r = std::max<int32_t>(-32768, std::min<int32_t>(32767, static_cast<int32_t>(grainStereo[i * 2 + 1]) + tonePcm));
                grainStereo[i * 2 + 0] = static_cast<int16_t>(l);
                grainStereo[i * 2 + 1] = static_cast<int16_t>(r);
            }
            testToneSamplesRemaining_.fetch_sub(take, std::memory_order_release);
        }

        int32_t grainPeak = 0;
        for (size_t i = 0; i < stereoCount; ++i) {
            const int32_t s = grainStereo[i];
            const int32_t a = s < 0 ? -s : s;
            if (a > grainPeak) {
                grainPeak = a;
            }
        }
        if (grainPeak > periodMaxPeak) {
            periodMaxPeak = grainPeak;
        }
        if (grainPeak > 0) {
            ++voiceGrains;
        } else {
            ++emptyGrains;
        }

        const bool isActiveGrain = hasVoice || hasStream || (toneRem > 0) || (grainPeak > 0);
        if (isActiveGrain) {
            silentStreak = 0;
        } else {
            ++silentStreak;
        }

        if (silentStreak > 20u) {
            pacingAnchorUs = 0;
            pacedFrames = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }

        ExternalPlaybackSink sinkCopy;
        {
            std::lock_guard<std::mutex> lock(sinkMutex_);
            sinkCopy = externalSink_;
        }
        if (sinkCopy && sinkCopy(grainStereo, static_cast<uint32_t>(grainFrames))) {
            prevUsedExternalSink = true;
            bufIdx ^= 1;
            playbackProgress_.fetch_add(1, std::memory_order_relaxed);
            playbackFramesPlayed_.fetch_add(static_cast<uint64_t>(grainFrames), std::memory_order_relaxed);
            voiceGrainCount_.store(voiceGrains, std::memory_order_relaxed);
            if (grainPeak > 0) {
                lastPeak_.store(grainPeak, std::memory_order_relaxed);
            }
            const uint64_t nowUs = nowAudioUs();
            if (pacingAnchorUs == 0 || nowUs < pacingAnchorUs) {
                pacingAnchorUs = nowUs;
                pacedFrames = 0;
            }
            pacedFrames += static_cast<uint64_t>(grainFrames);
            const uint64_t targetUs = pacingAnchorUs + (pacedFrames * 1000000ULL) / static_cast<uint64_t>(kSampleRate);
            if (nowUs > targetUs + 25000ULL) {
                // Re-anchor and wait one grain interval to avoid immediate burst (M10).
                const uint64_t oneGrainUs = (static_cast<uint64_t>(grainFrames) * 1000000ULL) / static_cast<uint64_t>(kSampleRate);
                pacingAnchorUs = nowUs;
                pacedFrames = static_cast<uint64_t>(grainFrames);
                std::this_thread::sleep_for(std::chrono::microseconds(oneGrainUs));
            } else if (targetUs > nowUs) {
                std::this_thread::sleep_for(std::chrono::microseconds(targetUs - nowUs));
            }
            continue;
        }
        if (prevUsedExternalSink) {
            prevUsedExternalSink = false;
            applyResumeFade = true;
            logNextHwResume = true;
        }
        pacingAnchorUs = 0;
        pacedFrames = 0;

        if (applyResumeFade) {
            applyResumeFade = false;
            const int fadeFrames = std::min(32, grainFrames);
            for (int i = 0; i < fadeFrames; ++i) {
                const float g = static_cast<float>(i + 1) / static_cast<float>(fadeFrames);
                grainStereo[i * 2 + 0] = static_cast<int16_t>(static_cast<float>(grainStereo[i * 2 + 0]) * g);
                grainStereo[i * 2 + 1] = static_cast<int16_t>(static_cast<float>(grainStereo[i * 2 + 1]) * g);
            }
        }

#ifdef __PS4__
        if (outHandle_ >= 0 && gAudioApi.outOutput) {
            const int32_t outRc = gAudioApi.outOutput(outHandle_, grainStereo);
            bufIdx ^= 1;
            lastOutRc_.store(outRc, std::memory_order_relaxed);
            voiceGrainCount_.store(voiceGrains, std::memory_order_relaxed);
            if (grainPeak > 0) {
                lastPeak_.store(grainPeak, std::memory_order_relaxed);
            }
            if (logNextHwResume) {
                logNextHwResume = false;
                uint16_t stOut = 0;
                uint8_t stCh = 0;
                int16_t stVol = 0;
                if (gAudioApi.outGetPortState) {
                    alignas(8) uint8_t rawSt[64] {};
                    if (gAudioApi.outGetPortState(outHandle_, rawSt) >= 0) {
                        std::memcpy(&stOut, rawSt + 0, sizeof(stOut));
                        std::memcpy(&stCh, rawSt + 2, sizeof(stCh));
                        std::memcpy(&stVol, rawSt + 4, sizeof(stVol));
                    }
                }
                char rbuf[200];
                std::snprintf(
                    rbuf,
                    sizeof(rbuf),
                    "RESUMED BG AudioOut u=0x%X port=%d h=0x%08X outRc=0x%08X stOut=0x%X ch=%u stVol=%d peak=%d",
                    static_cast<unsigned>(activeUserId_.load(std::memory_order_relaxed)),
                    activePortType_.load(std::memory_order_relaxed),
                    static_cast<unsigned>(outHandle_),
                    static_cast<unsigned>(outRc),
                    static_cast<unsigned>(stOut),
                    static_cast<unsigned>(stCh),
                    static_cast<int>(stVol),
                    grainPeak);
                PSC_LOG_INFO("AUD", rbuf);
            }

            if (outRc < 0) {
                ++consecutiveOutErrs;
                if (consecutiveOutErrs >= 10u) {
                    outHealth_.store(OutputHealth::Failed, std::memory_order_release);
                }
            } else {
                consecutiveOutErrs = 0;
                reopenBackoffMs = 500u;
                outHealth_.store(OutputHealth::Healthy, std::memory_order_release);
                playbackProgress_.fetch_add(1, std::memory_order_relaxed);
                playbackFramesPlayed_.fetch_add(static_cast<uint64_t>(grainFrames), std::memory_order_relaxed);
            }
            const uint64_t snapNowUs = nowAudioUs();
            if (snapNowUs >= nextDiagUpdateUs) {
                nextDiagUpdateUs = snapNowUs + 500000ULL;
                publishDiagSnapshot(true);
            }

            const bool firstNonZero = (grainPeak > 0 && voiceGrains == 1);
            const bool periodic = (voiceGrains > 0 && (voiceGrains % 1000ULL) == 0ULL && grainPeak > 0);
            const bool newErr = (outRc < 0 && outRc != lastOutRc);
            if (firstNonZero || periodic || newErr) {
                char buf[160];
                std::snprintf(
                    buf,
                    sizeof(buf),
                    "playback stats: handle=0x%08X voice=%llu empty=%llu peak=%d outRc=0x%08X",
                    static_cast<unsigned>(outHandle_),
                    static_cast<unsigned long long>(voiceGrains),
                    static_cast<unsigned long long>(emptyGrains),
                    periodMaxPeak,
                    static_cast<unsigned>(outRc));
                PSC_LOG_INFO("AUD", buf);
                periodMaxPeak = 0;
            }
            lastOutRc = outRc;
            const bool immediateResumeReopen = (outRc < 0 && applyResumeFade == false && consecutiveOutErrs == 1u &&
                                                lastStateOutput_.load(std::memory_order_relaxed) == 0);
            if ((outRc < 0 && (consecutiveOutErrs >= 10u || immediateResumeReopen)) &&
                gAudioApi.outClose && gAudioApi.outOpen) {
                // Attempt clean port reopen with fallback ports after AudioOut failure (AUDIO-01 / A1).
                const int32_t reopenUser = activeUserId_.load(std::memory_order_relaxed);
                const int32_t reopenPort = activePortType_.load(std::memory_order_relaxed);
                PSC_LOG_WARN("AUD", "Reopening AudioOut port after output error rc=" + std::to_string(outRc));
                gAudioApi.outClose(outHandle_);
                outHandle_ = -1;
                spkOpen_.store(false, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (running_.load(std::memory_order_acquire)) {
                    const uint32_t reopenGrain = static_cast<uint32_t>(std::max(kHwGrainSamples, grainFrames));
                    const std::pair<int32_t, int32_t> fallbacks[] = {
                        { reopenUser, reopenPort },
                        { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Bgm) },
                        { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Main) },
                        { userId_, static_cast<int32_t>(AudioOutPortPreference::Voice) },
                        { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Aux) },
                        { userId_, static_cast<int32_t>(AudioOutPortPreference::Personal) }
                    };
                    for (const auto& cand : fallbacks) {
                        const int32_t newH = gAudioApi.outOpen(
                            cand.first, cand.second, 0, reopenGrain, kSampleRate, PS4_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
                        if (newH >= 0) {
                            outHandle_ = newH;
                            activeUserId_.store(cand.first, std::memory_order_relaxed);
                            activePortType_.store(cand.second, std::memory_order_relaxed);
                            if (gAudioApi.outSetVolume) {
                                int32_t vols[8] = { 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768 };
                                lastVolRc_.store(gAudioApi.outSetVolume(newH, 0x3, vols), std::memory_order_relaxed);
                            }
                            spkOpen_.store(true, std::memory_order_relaxed);
                            consecutiveOutErrs = 0;
                            reopenBackoffMs = 500u;
                            logNextHwResume = true;
                            publishDiagSnapshot(true);
                            break;
                        }
                    }
                }
            }
        } else {
            outHealth_.store(OutputHealth::Failed, std::memory_order_release);
            // Cancellable self-recovery when all previous AudioOut opens failed (AUD-4).
            const uint64_t retryNowUs = nowAudioUs();
            if (retryNowUs >= nextReopenUs && gAudioApi.outOpen && running_.load(std::memory_order_acquire)) {
                nextReopenUs = retryNowUs + static_cast<uint64_t>(reopenBackoffMs) * 1000ULL;
                reopenBackoffMs = std::min<uint32_t>(2000u, reopenBackoffMs * 2u);
                const uint32_t reopenGrain = static_cast<uint32_t>(std::max(kHwGrainSamples, grainFrames));
                const std::pair<int32_t, int32_t> bgFallbacks[] = {
                    { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Bgm) },
                    { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Main) },
                    { userId_, static_cast<int32_t>(AudioOutPortPreference::Voice) },
                    { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Aux) },
                    { userId_, static_cast<int32_t>(AudioOutPortPreference::Personal) }
                };
                const std::pair<int32_t, int32_t> fgFallbacks[] = {
                    { userId_, static_cast<int32_t>(AudioOutPortPreference::Voice) },
                    { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Main) },
                    { 0xFF, static_cast<int32_t>(AudioOutPortPreference::Aux) },
                    { userId_, static_cast<int32_t>(AudioOutPortPreference::Personal) }
                };
                auto tryList = [&](const auto& list) -> bool {
                    for (const auto& cand : list) {
                        const int32_t newH = gAudioApi.outOpen(
                            cand.first, cand.second, 0, reopenGrain, kSampleRate, PS4_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
                        if (newH >= 0) {
                            outHandle_ = newH;
                            activeUserId_.store(cand.first, std::memory_order_relaxed);
                            activePortType_.store(cand.second, std::memory_order_relaxed);
                            if (gAudioApi.outSetVolume) {
                                int32_t vols[8] = { 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768 };
                                lastVolRc_.store(gAudioApi.outSetVolume(newH, 0x3, vols), std::memory_order_relaxed);
                            }
                            spkOpen_.store(true, std::memory_order_relaxed);
                            consecutiveOutErrs = 0;
                            logNextHwResume = true;
                            publishDiagSnapshot(true);
                            return true;
                        }
                    }
                    return false;
                };
                if (isBackgroundDaemon_) {
                    (void)tryList(bgFallbacks);
                } else {
                    (void)tryList(fgFallbacks);
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
#else
        if (logNextHwResume) {
            logNextHwResume = false;
            PSC_LOG_INFO("AUD", "RESUMED BG AudioOut (host) peak=" + std::to_string(grainPeak));
        }
        outHealth_.store(OutputHealth::Healthy, std::memory_order_release);
        playbackProgress_.fetch_add(1, std::memory_order_relaxed);
        playbackFramesPlayed_.fetch_add(static_cast<uint64_t>(grainFrames), std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
    }
}

bool Ps4Audio::waitForOutputReady(int timeoutMs) {
    const int clampedMs = std::max(0, timeoutMs);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(clampedMs);
    while (running_.load(std::memory_order_acquire)) {
        const OutputHealth h = outHealth_.load(std::memory_order_acquire);
        if (h == OutputHealth::Healthy) {
            return true;
        }
        if (h == OutputHealth::Failed) {
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return outHealth_.load(std::memory_order_acquire) == OutputHealth::Healthy;
}

}  // namespace pscordia
