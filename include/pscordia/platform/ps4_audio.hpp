#pragma once

#include "pscordia/core/config.hpp"
#include "pscordia/core/spsc_ring_buffer.hpp"
#include "pscordia/core/thread_util.hpp"

#include <atomic>
#include <cstdint>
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
    bool writePlaybackFrame48kStereo(const int16_t* src960Stereo);
    bool writeStreamPlaybackFrame48kStereo(const int16_t* src960Stereo);
    bool writeRawStereoSamples(const int16_t* srcStereo, size_t stereoSampleCount);
    void setExternalPlaybackSink(ExternalPlaybackSink sink);
    void playTestTone();

    void setMuted(bool muted);
    void setGainAndVolume(float inputGain, float outputVolume);
    std::string diagnosticStatus() const;
    bool isMuted() const { return muted_.load(std::memory_order_relaxed); }
    float currentMicRms() const { return micRms_.load(std::memory_order_relaxed); }
    bool isMicOpen() const { return micOpen_.load(std::memory_order_relaxed); }
    bool isSpeakerOpen() const { return spkOpen_.load(std::memory_order_relaxed); }
    uint64_t playbackHeartbeat() const { return playbackLiveness_.load(std::memory_order_relaxed); }
    uint64_t playbackLiveness() const { return playbackLiveness_.load(std::memory_order_relaxed); }
    uint64_t playbackProgress() const { return playbackProgress_.load(std::memory_order_relaxed); }
    uint64_t playbackFramesPlayed() const { return playbackFramesPlayed_.load(std::memory_order_relaxed); }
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
#ifdef __PS4__
    bool openOutputPortForRole(bool allowUnroutedFallback, bool interruptible);
#endif
    void captureLoop();
    void playbackLoop();

    std::atomic<bool> running_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> micOpen_{false};
    std::atomic<bool> spkOpen_{false};
    std::atomic<bool> outRouted_{false};
    std::atomic<OutputHealth> outHealth_{OutputHealth::Pending};
    std::atomic<uint64_t> playbackLiveness_{0};
    std::atomic<uint64_t> playbackProgress_{0};
    std::atomic<uint64_t> playbackFramesPlayed_{0};
    std::atomic<float> micRms_{0.0f};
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
    std::unique_ptr<SpscRingBuffer<int16_t, 32768>> playbackRing_;
    std::unique_ptr<SpscRingBuffer<int16_t, 32768>> streamPlaybackRing_;
};

}  // namespace pscordia
