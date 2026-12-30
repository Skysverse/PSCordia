#pragma once

#include "pscordia/core/thread_util.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace pscordia {

class Ps4Audio;

constexpr uint16_t kDefaultAudioBridgePort = 41909;
constexpr uint32_t kAudioPacketMagic = 0x50534155u;      // "PSAU"
constexpr uint32_t kAudioAckMagic = 0x5053414Bu;         // "PSAK" (legacy accepted AudioOut progress)
constexpr uint32_t kAudioAckFramesMagic = 0x46415350u;   // "PSAF" (cumulative played real frames)
constexpr uint32_t kAudioAckIdleMagic = 0x49415350u;     // "PSAI" (silence liveness only)
constexpr uint64_t kAudioAckLeaseTimeoutUs = 80000ULL;   // 80 ms internal lease (<=95 ms incl. daemon grain)
constexpr uint64_t kMaxAudioGrainAgeUs = 45000ULL;
constexpr int64_t kAudioAckLeaseTimeoutMs = 80;

/**
 * Localhost TCP relay for forwarding mixed 48 kHz stereo PCM grains from the
 * background daemon (PSCD00002) to either the foreground UI (PSCD00001) or the
 * GoldHEN in-game audio bridge (pscordia_audio.prx).
 *
 * - Candidate arbitration (AUD-1): unverified connections never evict a valid owner.
 * - Non-blocking TX cursor + absolute deadline (AUD-3): ACKs always polled before TX.
 * - Cumulative real-frame ACK PSAF (AUD-5): PSAI cannot mask unacked active PCM.
 */
class AudioFrameServer {
public:
    enum class DiagEventKind : uint8_t {
        None = 0,
        Accepted = 1,
        Promoted = 2,
        CandDropped = 3,
        OwnerDropped = 4,
        LeaseExpired = 5,
        Backpressure = 6
    };

    struct BridgeDiagEvent {
        uint64_t timeUs = 0;
        uint64_t gen = 0;
        DiagEventKind kind = DiagEventKind::None;
        int32_t psakAgeMs = -1;
        int32_t psaiAgeMs = -1;
        uint32_t sentFrames = 0;
        uint32_t ackedFrames = 0;
        uint32_t droppedAge = 0;
        uint32_t droppedCap = 0;
    };

    static constexpr size_t kDiagRingSize = 64;

    AudioFrameServer() = default;
    ~AudioFrameServer();

    AudioFrameServer(const AudioFrameServer&) = delete;
    AudioFrameServer& operator=(const AudioFrameServer&) = delete;

    using ClockUsFn = uint64_t (*)();

    bool start(uint16_t port = kDefaultAudioBridgePort);
    void stop();
    bool isRunning() const { return running_.load(std::memory_order_acquire); }
    void setClockUs(ClockUsFn fn) { clockFn_.store(fn, std::memory_order_relaxed); }
    uint16_t boundPort() const { return port_.load(std::memory_order_relaxed); }

    bool hasClient() const;
    uint64_t activeGeneration() const { return activeGen_.load(std::memory_order_relaxed); }
    bool publishStereoGrain(const int16_t* stereoSamples, uint32_t frameCount);
    std::vector<BridgeDiagEvent> snapshotDiagRing() const;

    // Shared 64-bit generation PSAF validator (also exercised directly by wrap-around tests).
    static bool advancePsafAck(uint32_t seq, uint64_t sentFrames, uint64_t& inOutPlayedFrames);

private:
    struct AudioGrainPacket {
        uint32_t frameCount = 0;
        uint64_t enqueuedUs = 0;
        std::vector<int16_t> samples;
    };

    uint64_t nowUs() const;
    void recordDiagEvent(const BridgeDiagEvent& ev);
    void runLoop();

    std::mutex lifecycleMutex_;
    std::atomic<uint16_t> port_{kDefaultAudioBridgePort};
    std::atomic<ClockUsFn> clockFn_{nullptr};
    int listenFd_ = -1;  // Owned exclusively by worker_ once started; closed on exit of runLoop().
    std::atomic<bool> running_{false};
    std::atomic<bool> clientConnected_{false};
    std::atomic<bool> clientHandshakeOk_{false};
    std::atomic<uint64_t> lastClientAckUs_{0};
    std::atomic<uint64_t> activeGen_{0};
    std::atomic<uint32_t> droppedCap_{0};
    std::atomic<uint32_t> droppedAge_{0};
    std::atomic<size_t> queuedCount_{0};
    LargeStackThread worker_;

    std::mutex queueMutex_;
    std::deque<AudioGrainPacket> queue_;

    mutable std::mutex diagMutex_;
    BridgeDiagEvent diagRing_[kDiagRingSize] {};
    size_t diagHead_ = 0;
    size_t diagCount_ = 0;
};

/**
 * Foreground UI TCP client that receives relayed 48 kHz stereo PCM grains from
 * pscordiad and pushes them into the foreground Ps4Audio instance while
 * reporting cumulative played frames (PSAF) or idle liveness (PSAI).
 */
class AudioFrameClient {
public:
    AudioFrameClient() = default;
    ~AudioFrameClient();

    AudioFrameClient(const AudioFrameClient&) = delete;
    AudioFrameClient& operator=(const AudioFrameClient&) = delete;

    void setActive(bool active, Ps4Audio* targetAudio, uint16_t port = kDefaultAudioBridgePort);
    bool isConnected() const { return connected_.load(std::memory_order_relaxed); }

private:
    void runLoop();

    std::atomic<bool> active_{false};
    std::atomic<bool> connected_{false};
    std::atomic<uint16_t> port_{kDefaultAudioBridgePort};
    std::atomic<Ps4Audio*> targetAudio_{nullptr};
    LargeStackThread worker_;
};

}  // namespace pscordia
