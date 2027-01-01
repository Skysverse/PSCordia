#pragma once

#include "pscordia/core/config.hpp"
#include "pscordia/core/spsc_ring_buffer.hpp"
#include "pscordia/core/thread_util.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace pscordia {

/**
 * Native 48 kHz PS4 audio bridge.
 * - In pscordiad (PSCD00002, PSCORDIA_STATIC_ORBIS_AUDIO=0): dynamically loads
 *   libSceAudioOut/libSceAudioIn and supports relaying mixed playback grains to
 *   a connected foreground UI client while keeping background fallback ready.
 * - In pscordia_ui (PSCD00001, PSCORDIA_STATIC_ORBIS_AUDIO=1): binds directly
 *   to statically linked libSceAudioOut/libSceAudioIn ELF imports without
 *   calling sceKernelDlsym or casting out-of-range OpenOrbis enums.
 */
class Ps4Audio {
public:
    using ExternalPlaybackSink = std::function<bool(const int16_t* stereoSamples, uint32_t frameCount)>;

    enum class OutputHealth : uint8_t {
        Pending = 0,
        Healthy = 1,
        Failed = 2
    };

    struct CaptureDiag {
        bool micOpen = false;
        bool captureThreadRunning = false;
        bool stale = false;
        bool blockedInCall = false;
        int32_t lastRc = 0;
        uint32_t failStreak = 0;
        uint64_t calls = 0;
        uint64_t successes = 0;
        uint64_t lastEnterUs = 0;
        uint64_t lastReturnUs = 0;
        uint64_t lastOkUs = 0;
        uint64_t droppedFrames = 0;
        float preGainRms = 0.0f;
        float postGainRms = 0.0f;
        uint32_t sampleRate = 0;
        // Per-window latched stats so transient errors between periodic logs are never missed.
        int32_t winLastErrRc = 0;
        uint32_t winMaxFailStreak = 0;
        uint64_t winErrCount = 0;
        uint64_t winMaxCallUs = 0;
    };

#ifndef __PS4__
    struct HostAudioMockOps {
        int32_t (*outInit)() = nullptr;
        int32_t (*outOpen)(int32_t userId, int32_t portType, int32_t index, uint32_t len, uint32_t freq, uint32_t param) = nullptr;
        int32_t (*outSetVolume)(int32_t handle, int32_t flag, int32_t* vols) = nullptr;
        int32_t (*outGetPortState)(int32_t handle, void* state) = nullptr;
        int32_t (*outOutput)(int32_t handle, const void* ptr) = nullptr;
        int32_t (*outClose)(int32_t handle) = nullptr;

        int32_t (*inInit)() = nullptr;
        int32_t (*inOpen)(int32_t userId, uint32_t type, uint32_t index, uint32_t len, uint32_t freq, uint32_t param) = nullptr;
        int32_t (*inInput)(int32_t handle, void* ptr) = nullptr;
        int32_t (*inClose)(int32_t handle) = nullptr;
    };

    static void setHostAudioMockOps(const HostAudioMockOps* ops);
#endif

    static constexpr int kSampleRate = 48000;
    static constexpr int kOpusFrameSamples = 960;   // 20 ms @ 48 kHz
    static constexpr int kHwGrainSamples = 256;     // Base hardware grain multiple
    static constexpr int kMaxHwGrainSamples = 512;  // VOICE (2) prefers 512, fallback 256

    Ps4Audio();
    ~Ps4Audio();

    Ps4Audio(const Ps4Audio&) = delete;
    Ps4Audio& operator=(const Ps4Audio&) = delete;

    bool init(int32_t userId,
              const AudioConfig& cfg,
              bool enableMicCapture = true,
              bool isBackgroundDaemon = false);
    void shutdown();

    bool readMicFrame48kMono(int16_t* dst960);

    // Phone-mic bridge: when active, readMicFrame48kMono() serves injected phone audio
    // (48 kHz mono PCM16) instead of the local hardware mic. Producer is the
    // PhoneMicServer accept thread; consumer is the VoiceEngine mediaLoop — a single
    // producer/consumer pair, matching the SPSC ring's contract.
    void setPhoneMicActive(bool active);
    bool isPhoneMicActive() const { return phoneMicActive_.load(std::memory_order_relaxed); }
    // Push raw 48 kHz mono PCM16 from the phone. Returns the number of samples accepted.
    size_t pushPhoneMicPcm48kMono(const int16_t* samples, size_t count);

    bool writePlaybackFrame48kStereo(const int16_t* src960Stereo);
    bool writeStreamPlaybackFrame48kStereo(const int16_t* src960Stereo);
    bool writeRawStereoSamples(const int16_t* srcStereo, size_t stereoSampleCount);

    // Generation-isolated relay queue (REL-1): guarantees an in-flight write from
    // an older TCP connection can NEVER credit a newer connection's PSAF counter.
    uint64_t beginRelaySession();
    void endRelaySession(uint64_t gen);
    bool writeRelayStereoSamples(uint64_t gen, const int16_t* srcStereo, size_t stereoSampleCount);
    uint64_t relaySessionFramesPlayed(uint64_t gen) const;
    uint64_t relaySessionDroppedFrames(uint64_t gen) const;

    void setExternalPlaybackSink(ExternalPlaybackSink sink);
    void playTestTone();

    void setMuted(bool muted);
    void setGainAndVolume(float inputGain, float outputVolume);
    std::string diagnosticStatus() const;
    CaptureDiag captureDiag() const;
    CaptureDiag consumeCaptureDiagWindow();
    bool isRunning() const { return running_.load(std::memory_order_acquire); }
    bool isMuted() const { return muted_.load(std::memory_order_relaxed); }
    float currentMicRms() const { return micRms_.load(std::memory_order_relaxed); }
    bool isMicOpen() const { return micOpen_.load(std::memory_order_relaxed); }
    bool isCaptureThreadRunning() const { return captureThreadRunning_.load(std::memory_order_acquire); }
    bool isSpeakerOpen() const { return spkOpen_.load(std::memory_order_relaxed); }
    uint64_t playbackHeartbeat() const { return playbackLiveness_.load(std::memory_order_relaxed); }
    uint64_t playbackLiveness() const { return playbackLiveness_.load(std::memory_order_relaxed); }
    uint64_t playbackProgress() const { return playbackProgress_.load(std::memory_order_relaxed); }
    uint64_t playbackFramesPlayed() const { return playbackFramesPlayed_.load(std::memory_order_relaxed); }
    uint64_t playbackDroppedFrames() const { return playbackDroppedFrames_.load(std::memory_order_relaxed); }
    OutputHealth outputHealth() const { return outHealth_.load(std::memory_order_acquire); }
    bool waitForOutputReady(int timeoutMs);
    bool isPlaybackHealthy() const {
        return running_.load(std::memory_order_acquire) &&
               outHealth_.load(std::memory_order_acquire) == OutputHealth::Healthy;
    }
    bool isRelayEligible() const {
        return isPlaybackHealthy() && outRouted_.load(std::memory_order_acquire);
    }
    int32_t userId() const { return userId_; }

private:
    bool hasHwAudio() const;
    int32_t hwOutOpen(int32_t userId, int32_t portType, int32_t index, uint32_t len, uint32_t freq, uint32_t param);
    int32_t hwOutSetVolume(int32_t handle, int32_t flag, int32_t* vols);
    int32_t hwOutGetPortState(int32_t handle, void* state);
    int32_t hwOutOutput(int32_t handle, const void* ptr);
    int32_t hwOutClose(int32_t handle);
    bool hasHwOutGetPortState() const;
    bool hasHwOutOutput() const;
    bool hasHwOutOpen() const;
    bool hasHwOutClose() const;
    bool hasHwInInput() const;
    int32_t hwInInput(int32_t handle, void* ptr);
    int32_t hwInClose(int32_t handle);

    bool tryOpenSingleCandidate(int32_t targetUserId, int32_t portType, bool allowUnrouted, bool& outSawPortFull);
    bool openOutputPortForRole(bool allowUnroutedFallback, bool interruptible);
    bool tryRecoverOutputNonBlocking(uint32_t& bgmRecoveryRound, bool& outLogNextHwResume);
    void captureLoop();
    void playbackLoop();

    std::atomic<bool> running_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> micOpen_{false};
    std::atomic<bool> captureThreadRunning_{false};
    std::atomic<bool> spkOpen_{false};
    std::atomic<bool> outRouted_{false};
    std::atomic<OutputHealth> outHealth_{OutputHealth::Pending};
    std::atomic<uint64_t> playbackLiveness_{0};
    std::atomic<uint64_t> playbackProgress_{0};
    std::atomic<uint64_t> playbackFramesPlayed_{0};
    std::atomic<uint64_t> playbackDroppedFrames_{0};
    std::atomic<float> micRms_{0.0f};
    std::atomic<float> capPreGainRms_{0.0f};
    std::atomic<int32_t> capLastRc_{0};
    std::atomic<uint32_t> capFailStreak_{0};
    std::atomic<uint64_t> capCalls_{0};
    std::atomic<uint64_t> capSuccesses_{0};
    std::atomic<uint64_t> capLastEnterUs_{0};
    std::atomic<uint64_t> capLastReturnUs_{0};
    std::atomic<uint64_t> capLastOkUs_{0};
    std::atomic<uint64_t> capDroppedFrames_{0};
    std::atomic<uint32_t> capSampleRate_{16000};
    mutable std::mutex capWinMutex_;
    int32_t capWinLastErrRc_ = 0;
    uint32_t capWinMaxFailStreak_ = 0;
    uint64_t capWinErrCount_ = 0;
    uint64_t capWinMaxCallUs_ = 0;
    std::atomic<int> testToneSamplesRemaining_{0};
    int testToneSamplePos_ = 0;

    int32_t userId_ = 0;
    int32_t inHandle_ = -1;
    int32_t outHandle_ = -1;
    int outGrainSamples_ = kHwGrainSamples;
    bool micCaptureEnabled_ = true;
    uint32_t inSampleRate_ = 16000;
    int16_t prevMicSample_ = 0;
    float micDcPrevIn_ = 0.0f;
    float micDcPrevOut_ = 0.0f;
    int16_t lastOutL_ = 0;
    int16_t lastOutR_ = 0;
    std::atomic<float> inputGain_{1.0f};
    std::atomic<float> outputVolume_{1.0f};
    std::atomic<bool> phoneMicActive_{false};

#ifndef __PS4__
    const HostAudioMockOps* activeMockOps_ = nullptr;
#endif

    mutable std::mutex relayQueueMutex_;
    std::deque<int16_t> relayPcmQueue_;
    uint64_t relayGenCounter_ = 0;
    uint64_t activeRelayGen_ = 0;
    uint64_t relayGenPlayedFrames_ = 0;
    uint64_t relayGenDroppedFrames_ = 0;

    std::mutex sinkMutex_;
    ExternalPlaybackSink externalSink_;
    mutable std::shared_mutex ringLifecycleMutex_;
    mutable std::mutex diagMutex_;
    std::string diagSnapshot_{"pending"};
    bool isBackgroundDaemon_ = false;

    std::atomic<int32_t> requestedPortType_{-1};
    std::atomic<int32_t> activePortType_{-1};
    std::atomic<int32_t> activeUserId_{0};
    std::atomic<int32_t> lastVolRc_{0};
    std::atomic<int32_t> lastOutRc_{0};
    mutable std::atomic<uint16_t> lastStateOutput_{0};
    mutable std::atomic<uint8_t> lastStateChannels_{0};
    mutable std::atomic<int16_t> lastStateVolume_{0};
    std::atomic<int32_t> lastPeak_{0};
    std::atomic<uint64_t> voiceGrainCount_{0};

    LargeStackThread captureThread_;
    LargeStackThread playbackThread_;

    // Heap-allocated to keep stack usage minimal under musl/Orbis
    std::unique_ptr<SpscRingBuffer<int16_t, 16384>> micRing_;
    std::unique_ptr<SpscRingBuffer<int16_t, 16384>> phoneMicRing_;
    std::unique_ptr<SpscRingBuffer<int16_t, 32768>> playbackRing_;
    std::unique_ptr<SpscRingBuffer<int16_t, 32768>> streamPlaybackRing_;
};

}  // namespace pscordia
