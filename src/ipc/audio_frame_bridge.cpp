#include "pscordia/ipc/audio_frame_bridge.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/platform/ps4_audio.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace pscordia {

namespace {

constexpr size_t kMaxQueuedAudioGrains = 4;
constexpr uint32_t kMaxGrainFrames = 1024;
constexpr uint64_t kSendBudgetUs = 60000ULL;
constexpr uint64_t kHandshakeTimeoutUs = 250000ULL;
constexpr uint64_t kClientAckIntervalUs = 25000ULL;

uint64_t defaultBridgeUs() {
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

bool setNonBlocking(int fd) {
    const int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) {
        return false;
    }
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
}

bool isValidHandshakeMagic(uint32_t magic) {
    return magic == kAudioAckIdleMagic ||
           magic == kAudioAckMagic ||
           magic == kAudioAckFramesMagic;
}

bool sendAckPacket(int fd, uint32_t magic, uint32_t counter) {
    const uint32_t ack[2] { magic, counter };
    const uint8_t* p = reinterpret_cast<const uint8_t*>(ack);
    size_t sent = 0;
    const uint64_t deadlineUs = defaultBridgeUs() + 40000ULL;
    while (sent < sizeof(ack)) {
        const ssize_t n = send(fd, p + sent, sizeof(ack) - sent, 0);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (defaultBridgeUs() >= deadlineUs) {
                return false;
            }
            continue;
        }
        return false;
    }
    return true;
}

bool hasNonZeroSample(const int16_t* pcm, size_t sampleCount) {
    for (size_t i = 0; i < sampleCount; ++i) {
        if (pcm[i] != 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

AudioFrameServer::~AudioFrameServer() {
    stop();
}

uint64_t AudioFrameServer::nowUs() const {
    const ClockUsFn fn = clockFn_.load(std::memory_order_relaxed);
    return fn ? fn() : defaultBridgeUs();
}

void AudioFrameServer::recordDiagEvent(const BridgeDiagEvent& ev) {
    std::lock_guard<std::mutex> lk(diagMutex_);
    diagRing_[diagHead_] = ev;
    diagHead_ = (diagHead_ + 1u) % kDiagRingSize;
    if (diagCount_ < kDiagRingSize) {
        ++diagCount_;
    }
}

std::vector<AudioFrameServer::BridgeDiagEvent> AudioFrameServer::snapshotDiagRing() const {
    std::lock_guard<std::mutex> lk(diagMutex_);
    std::vector<BridgeDiagEvent> out;
    out.reserve(diagCount_);
    const size_t start = (diagCount_ == kDiagRingSize) ? diagHead_ : 0u;
    for (size_t i = 0; i < diagCount_; ++i) {
        out.push_back(diagRing_[(start + i) % kDiagRingSize]);
    }
    return out;
}

bool AudioFrameServer::hasClient() const {
    if (!running_.load(std::memory_order_relaxed) ||
        !clientConnected_.load(std::memory_order_relaxed) ||
        !clientHandshakeOk_.load(std::memory_order_relaxed)) {
        return false;
    }
    const uint64_t lastAck = lastClientAckUs_.load(std::memory_order_relaxed);
    const uint64_t cur = nowUs();
    return cur >= lastAck && (cur - lastAck) < kAudioAckLeaseTimeoutUs;
}

bool AudioFrameServer::advancePsafAck(uint32_t seq, uint64_t sentFrames, uint64_t& inOutPlayedFrames) {
    const uint32_t delta = seq - static_cast<uint32_t>(inOutPlayedFrames);
    const uint64_t outstanding = (sentFrames >= inOutPlayedFrames) ? (sentFrames - inOutPlayedFrames) : 0ULL;
    if (delta == 0u || delta >= 0x80000000u || static_cast<uint64_t>(delta) > outstanding) {
        return false;
    }
    inOutPlayedFrames += static_cast<uint64_t>(delta);
    return true;
}

bool AudioFrameServer::start(uint16_t port) {
    std::lock_guard<std::mutex> lc(lifecycleMutex_);
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (listenFd_ >= 0) {
        close(listenFd_);
        listenFd_ = -1;
    }
    running_.store(true, std::memory_order_release);
    port_.store(port, std::memory_order_relaxed);
    clientConnected_.store(false, std::memory_order_relaxed);
    clientHandshakeOk_.store(false, std::memory_order_relaxed);
    lastClientAckUs_.store(0, std::memory_order_relaxed);
    activeGen_.store(0, std::memory_order_relaxed);
    droppedCap_.store(0, std::memory_order_relaxed);
    droppedAge_.store(0, std::memory_order_relaxed);
    queuedCount_.store(0, std::memory_order_relaxed);

    listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) {
        running_.store(false);
        return false;
    }

    int opt = 1;
    setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (!setNonBlocking(listenFd_)) {
        close(listenFd_);
        listenFd_ = -1;
        running_.store(false);
        return false;
    }

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || listen(listenFd_, 4) < 0) {
        close(listenFd_);
        listenFd_ = -1;
        running_.store(false);
        return false;
    }

    socklen_t addrLen = sizeof(addr);
    if (getsockname(listenFd_, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0) {
        port_.store(ntohs(addr.sin_port), std::memory_order_relaxed);
    }

    if (!worker_.start([this]() { runLoop(); }, 256u * 1024u)) {
        close(listenFd_);
        listenFd_ = -1;
        running_.store(false);
        return false;
    }
    PSC_LOG_INFO("AUD-IPC", "AudioFrameServer listening on 127.0.0.1:" +
                 std::to_string(port_.load(std::memory_order_relaxed)));
    return true;
}

void AudioFrameServer::stop() {
    std::lock_guard<std::mutex> lc(lifecycleMutex_);
    running_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
    if (listenFd_ >= 0) {
        close(listenFd_);
        listenFd_ = -1;
    }
    clientConnected_.store(false, std::memory_order_relaxed);
    clientHandshakeOk_.store(false, std::memory_order_relaxed);
    activeGen_.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(queueMutex_);
    queue_.clear();
    queuedCount_.store(0, std::memory_order_relaxed);
}

bool AudioFrameServer::publishStereoGrain(const int16_t* stereoSamples, uint32_t frameCount) {
    if (!stereoSamples || frameCount == 0 || frameCount > kMaxGrainFrames) {
        return false;
    }

    // Revalidate active client & generation inside queueMutex_ so stale grains never leak (AUD-1).
    std::lock_guard<std::mutex> lock(queueMutex_);
    if (!hasClient()) {
        return false;
    }
    while (queue_.size() >= kMaxQueuedAudioGrains) {
        queue_.pop_front();
        droppedCap_.fetch_add(1, std::memory_order_relaxed);
    }
    AudioGrainPacket pkt;
    pkt.frameCount = frameCount;
    pkt.enqueuedUs = nowUs();
    const size_t sampleCount = static_cast<size_t>(frameCount) * 2u;
    pkt.samples.assign(stereoSamples, stereoSamples + sampleCount);
    queue_.push_back(std::move(pkt));
    queuedCount_.store(queue_.size(), std::memory_order_relaxed);
    return true;
}

void AudioFrameServer::runLoop() {
    int ownerFd = -1;
    uint64_t nextGen = 0;
    uint64_t ownerGen = 0;
    uint8_t ackBuf[8] {};
    size_t ackGot = 0;
    bool hasAckSeq = false;
    uint32_t lastAckSeq = 0;
    bool hasIdleSeq = false;
    uint32_t lastIdleSeq = 0;
    bool usesPsaf = false;
    bool usesLegacyPsak = false;
    uint64_t sentFrames = 0;
    uint64_t playedFrames = 0;
    uint64_t activeEndFrames = 0;
    uint64_t lastPsakUs = 0;
    uint64_t lastPsaiUs = 0;

    // Separate candidate slot so unverified connections never evict a valid owner (AUD-1).
    int candFd = -1;
    uint64_t candAcceptUs = 0;
    uint8_t candAckBuf[8] {};
    size_t candAckGot = 0;

    // Non-blocking TX cursor with absolute packet deadline (AUD-3).
    std::vector<uint8_t> txBuf;
    txBuf.reserve(8u + kMaxGrainFrames * 4u);
    bool txInFlight = false;
    size_t txOffset = 0;
    size_t txLen = 0;
    uint64_t txDeadlineUs = 0;
    bool txHasNonZero = false;
    uint32_t txFrames = 0;

    auto makeDiag = [&](DiagEventKind kind, uint64_t gen, uint64_t now) -> BridgeDiagEvent {
        BridgeDiagEvent ev;
        ev.timeUs = now;
        ev.gen = gen;
        ev.kind = kind;
        ev.psakAgeMs = (lastPsakUs > 0 && now >= lastPsakUs)
            ? static_cast<int32_t>((now - lastPsakUs) / 1000ULL) : -1;
        ev.psaiAgeMs = (lastPsaiUs > 0 && now >= lastPsaiUs)
            ? static_cast<int32_t>((now - lastPsaiUs) / 1000ULL) : -1;
        ev.sentFrames = static_cast<uint32_t>(sentFrames);
        ev.ackedFrames = static_cast<uint32_t>(playedFrames);
        ev.droppedAge = droppedAge_.load(std::memory_order_relaxed);
        ev.droppedCap = droppedCap_.load(std::memory_order_relaxed);
        return ev;
    };

    auto dropCand = [&](const char* reason) {
        if (candFd >= 0) {
            close(candFd);
            candFd = -1;
        }
        candAcceptUs = 0;
        candAckGot = 0;
        recordDiagEvent(makeDiag(DiagEventKind::CandDropped, ownerGen, nowUs()));
        PSC_LOG_INFO("AUD-IPC", std::string("Unverified relay candidate dropped (") + reason + ")");
    };

    auto resetOwnerStateLocked = [&]() {
        txInFlight = false;
        txOffset = 0;
        txLen = 0;
        txDeadlineUs = 0;
        txHasNonZero = false;
        txFrames = 0;
        ackGot = 0;
        hasAckSeq = false;
        lastAckSeq = 0;
        hasIdleSeq = false;
        lastIdleSeq = 0;
        usesPsaf = false;
        usesLegacyPsak = false;
        sentFrames = 0;
        playedFrames = 0;
        activeEndFrames = 0;
        lastPsakUs = 0;
        lastPsaiUs = 0;
        queue_.clear();
        queuedCount_.store(0, std::memory_order_relaxed);
    };

    auto dropOwner = [&](const char* reason, DiagEventKind kind) {
        const uint64_t dropNowUs = nowUs();
        const bool hadPcmPending = (playedFrames < activeEndFrames);
        const BridgeDiagEvent ev = makeDiag(kind, ownerGen, dropNowUs);
        recordDiagEvent(ev);
        if (ownerFd >= 0) {
            close(ownerFd);
            ownerFd = -1;
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            resetOwnerStateLocked();
            activeGen_.store(0, std::memory_order_relaxed);
        }
        clientConnected_.store(false, std::memory_order_relaxed);
        clientHandshakeOk_.store(false, std::memory_order_relaxed);
        lastClientAckUs_.store(0, std::memory_order_relaxed);
        ownerGen = 0;
        PSC_LOG_INFO("AUD-IPC", std::string("Relay audio client dropped (") + reason +
                                " gen=" + std::to_string(ev.gen) +
                                " psakAgeMs=" + std::to_string(ev.psakAgeMs) +
                                " psaiAgeMs=" + std::to_string(ev.psaiAgeMs) +
                                " sentF=" + std::to_string(ev.sentFrames) +
                                " ackF=" + std::to_string(ev.ackedFrames) +
                                " dropAge=" + std::to_string(ev.droppedAge) +
                                " dropCap=" + std::to_string(ev.droppedCap) +
                                " pcmPending=" + (hadPcmPending ? "1" : "0") +
                                "); resuming background AudioOut");
    };

    auto applyOwnerAck = [&](uint32_t magic, uint32_t seq, uint64_t ackNowUs) -> bool {
        if (magic == kAudioAckFramesMagic) {
            if (usesLegacyPsak) {
                return true;
            }
            if (advancePsafAck(seq, sentFrames, playedFrames)) {
                usesPsaf = true;
                lastPsakUs = ackNowUs;
                lastClientAckUs_.store(ackNowUs, std::memory_order_relaxed);
                clientHandshakeOk_.store(true, std::memory_order_relaxed);
            }
            return true;
        }
        if (magic == kAudioAckMagic) {
            if (usesPsaf) {
                return true;
            }
            if (!hasAckSeq || static_cast<int32_t>(seq - lastAckSeq) > 0) {
                usesLegacyPsak = true;
                hasAckSeq = true;
                lastAckSeq = seq;
                lastPsakUs = ackNowUs;
                activeEndFrames = playedFrames;
                lastClientAckUs_.store(ackNowUs, std::memory_order_relaxed);
                clientHandshakeOk_.store(true, std::memory_order_relaxed);
            }
            return true;
        }
        if (magic == kAudioAckIdleMagic) {
            // Silence liveness ACK cannot renew lease while active PCM is unacked (REL-1).
            if (playedFrames >= activeEndFrames &&
                (!hasIdleSeq || static_cast<int32_t>(seq - lastIdleSeq) > 0)) {
                hasIdleSeq = true;
                lastIdleSeq = seq;
                lastPsaiUs = ackNowUs;
                lastClientAckUs_.store(ackNowUs, std::memory_order_relaxed);
                clientHandshakeOk_.store(true, std::memory_order_relaxed);
            }
            return true;
        }
        return false;
    };

    while (running_.load(std::memory_order_relaxed)) {
        pollfd pfds[3] {};
        nfds_t nfds = 0;
        int listenIdx = -1;
        int ownerIdx = -1;
        int candIdx = -1;

        if (listenFd_ >= 0) {
            listenIdx = static_cast<int>(nfds);
            pfds[nfds].fd = listenFd_;
            pfds[nfds].events = POLLIN;
            ++nfds;
        }
        if (ownerFd >= 0) {
            ownerIdx = static_cast<int>(nfds);
            pfds[nfds].fd = ownerFd;
            pfds[nfds].events = static_cast<short>(POLLIN | (txInFlight ? POLLOUT : 0));
            ++nfds;
        }
        if (candFd >= 0) {
            candIdx = static_cast<int>(nfds);
            pfds[nfds].fd = candFd;
            pfds[nfds].events = POLLIN;
            ++nfds;
        }

        if (nfds > 0) {
            const int pollTimeoutMs =
                (ownerFd >= 0 && !txInFlight && queuedCount_.load(std::memory_order_relaxed) > 0) ? 0 : 2;
            poll(pfds, nfds, pollTimeoutMs);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        if (!running_.load(std::memory_order_relaxed)) {
            break;
        }

        // 0. Enforce strict owner lease expiration BEFORE applying late ACKs (REL-2).
        if (ownerFd >= 0) {
            const uint64_t preAckUs = nowUs();
            const uint64_t preLastAck = lastClientAckUs_.load(std::memory_order_relaxed);
            if (preAckUs >= preLastAck && (preAckUs - preLastAck) >= kAudioAckLeaseTimeoutUs) {
                dropOwner("lease expired", DiagEventKind::LeaseExpired);
            }
        }

        // 1. Always process incoming owner ACKs BEFORE TX or accept churn (AUD-3).
        if (ownerFd >= 0 && ownerIdx >= 0) {
            if ((pfds[ownerIdx].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                dropOwner("socket hangup", DiagEventKind::OwnerDropped);
            } else {
                bool ownerFailed = false;
                while (ownerFd >= 0) {
                    const ssize_t n = recv(ownerFd, ackBuf + ackGot, sizeof(ackBuf) - ackGot, 0);
                    if (n > 0) {
                        ackGot += static_cast<size_t>(n);
                        if (ackGot == sizeof(ackBuf)) {
                            uint32_t magic = 0;
                            uint32_t seq = 0;
                            std::memcpy(&magic, ackBuf, sizeof(magic));
                            std::memcpy(&seq, ackBuf + 4, sizeof(seq));
                            ackGot = 0;
                            if (!applyOwnerAck(magic, seq, nowUs())) {
                                ownerFailed = true;
                                break;
                            }
                        }
                        continue;
                    }
                    if (n == 0) {
                        ownerFailed = true;
                        break;
                    }
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    ownerFailed = true;
                    break;
                }
                if (ownerFailed) {
                    dropOwner("EOF/bad ACK", DiagEventKind::OwnerDropped);
                }
            }
        }

        // 2. Accept new connections into the candidate slot WITHOUT evicting ownerFd (AUD-1).
        if (listenIdx >= 0 && (pfds[listenIdx].revents & POLLIN) != 0) {
            const int newFd = accept(listenFd_, nullptr, nullptr);
            if (newFd >= 0) {
                if (!setNonBlocking(newFd)) {
                    close(newFd);
                } else {
                    if (candFd >= 0) {
                        close(candFd);
                        candFd = -1;
                    }
                    int nodelay = 1;
                    setsockopt(newFd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
                    int sndBuf = 8192;
                    setsockopt(newFd, SOL_SOCKET, SO_SNDBUF, &sndBuf, sizeof(sndBuf));
                    candFd = newFd;
                    candAcceptUs = nowUs();
                    candAckGot = 0;
                    recordDiagEvent(makeDiag(DiagEventKind::Accepted, ownerGen, candAcceptUs));
                    PSC_LOG_INFO("AUD-IPC", "Relay audio candidate accepted; awaiting handshake");
                }
            }
        }

        // 3. Validate candidate handshake and promote only when verified (AUD-1).
        if (candFd >= 0 && candIdx >= 0) {
            if ((pfds[candIdx].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                dropCand("candidate hangup");
            } else {
                bool candFailed = false;
                bool promoted = false;
                while (candFd >= 0) {
                    const ssize_t n = recv(candFd, candAckBuf + candAckGot, sizeof(candAckBuf) - candAckGot, 0);
                    if (n > 0) {
                        candAckGot += static_cast<size_t>(n);
                        if (candAckGot == sizeof(candAckBuf)) {
                            uint32_t magic = 0;
                            uint32_t seq = 0;
                            std::memcpy(&magic, candAckBuf, sizeof(magic));
                            std::memcpy(&seq, candAckBuf + 4, sizeof(seq));
                            candAckGot = 0;
                            if (!isValidHandshakeMagic(magic)) {
                                candFailed = true;
                                break;
                            }
                            const uint64_t promoUs = nowUs();
                            // REL-3: NO candidate (PSAI/PSAK/PSAF) may evict a healthy active owner.
                            if (ownerFd >= 0 && hasClient()) {
                                PSC_LOG_INFO("AUD-IPC", "Rejecting relay candidate while active owner lease is healthy");
                                candFailed = true;
                                break;
                            }
                            if (magic == kAudioAckFramesMagic && seq != 0u) {
                                candFailed = true;
                                break;
                            }
                            const bool replaced = (ownerFd >= 0);
                            if (ownerFd >= 0) {
                                close(ownerFd);
                                ownerFd = -1;
                            }
                            ownerFd = candFd;
                            candFd = -1;
                            candAcceptUs = 0;
                            ownerGen = ++nextGen;
                            {
                                std::lock_guard<std::mutex> lock(queueMutex_);
                                resetOwnerStateLocked();
                                activeGen_.store(ownerGen, std::memory_order_relaxed);
                            }
                            clientConnected_.store(true, std::memory_order_relaxed);
                            clientHandshakeOk_.store(false, std::memory_order_relaxed);
                            if (magic == kAudioAckFramesMagic) {
                                usesPsaf = true;
                                playedFrames = 0;
                                lastPsakUs = promoUs;
                                lastClientAckUs_.store(promoUs, std::memory_order_relaxed);
                                clientHandshakeOk_.store(true, std::memory_order_relaxed);
                            } else {
                                applyOwnerAck(magic, seq, promoUs);
                            }
                            recordDiagEvent(makeDiag(DiagEventKind::Promoted, ownerGen, promoUs));
                            PSC_LOG_INFO("AUD-IPC", "Relay audio client promoted (gen=" +
                                         std::to_string(ownerGen) + " replaced=" + (replaced ? "1" : "0") + ")");
                            promoted = true;
                            break;
                        }
                        continue;
                    }
                    if (n == 0) {
                        candFailed = true;
                        break;
                    }
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    candFailed = true;
                    break;
                }
                if (!promoted && candFailed) {
                    dropCand("EOF/bad handshake");
                }
            }
        }

        const uint64_t curUs = nowUs();
        if (candFd >= 0 && curUs >= candAcceptUs && (curUs - candAcceptUs) >= kHandshakeTimeoutUs) {
            dropCand("handshake timeout");
        }

        if (ownerFd < 0) {
            continue;
        }

        // 4. Enforce owner ACK lease expiration.
        const uint64_t lastAck = lastClientAckUs_.load(std::memory_order_relaxed);
        if (curUs >= lastAck && (curUs - lastAck) >= kAudioAckLeaseTimeoutUs) {
            dropOwner("lease expired", DiagEventKind::LeaseExpired);
            continue;
        }

        // 5. Dequeue next non-expired grain if no partial TX is in flight (AUD-3).
        if (!txInFlight) {
            AudioGrainPacket pkt;
            bool hasPkt = false;
            {
                std::lock_guard<std::mutex> lock(queueMutex_);
                while (!queue_.empty()) {
                    AudioGrainPacket cand = std::move(queue_.front());
                    queue_.pop_front();
                    if (curUs >= cand.enqueuedUs && (curUs - cand.enqueuedUs) > kMaxAudioGrainAgeUs) {
                        droppedAge_.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                    pkt = std::move(cand);
                    hasPkt = true;
                    break;
                }
                queuedCount_.store(queue_.size(), std::memory_order_relaxed);
            }
            if (hasPkt) {
                const uint32_t hdr[2] { kAudioPacketMagic, pkt.frameCount };
                const size_t byteLen = pkt.samples.size() * sizeof(int16_t);
                txBuf.resize(sizeof(hdr) + byteLen);
                std::memcpy(txBuf.data(), hdr, sizeof(hdr));
                std::memcpy(txBuf.data() + sizeof(hdr), pkt.samples.data(), byteLen);
                txInFlight = true;
                txOffset = 0;
                txLen = txBuf.size();
                txDeadlineUs = curUs + kSendBudgetUs;
                txHasNonZero = hasNonZeroSample(pkt.samples.data(), pkt.samples.size());
                txFrames = pkt.frameCount;
            }
        }

        // 6. Advance non-blocking TX cursor under absolute packet deadline (AUD-3).
        if (txInFlight) {
            if (curUs >= txDeadlineUs) {
                dropOwner("send backpressure", DiagEventKind::Backpressure);
                continue;
            }
            while (txOffset < txLen) {
                const ssize_t n = send(ownerFd, txBuf.data() + txOffset, txLen - txOffset, 0);
                if (n > 0) {
                    txOffset += static_cast<size_t>(n);
                    continue;
                }
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    break;
                }
                dropOwner("send error", DiagEventKind::Backpressure);
                break;
            }
            if (ownerFd >= 0 && txInFlight && txOffset == txLen) {
                txInFlight = false;
                sentFrames += static_cast<uint64_t>(txFrames);
                if (txHasNonZero) {
                    activeEndFrames = sentFrames;
                }
            }
        }
    }

    if (candFd >= 0) {
        close(candFd);
    }
    if (ownerFd >= 0) {
        close(ownerFd);
    }
    if (listenFd_ >= 0) {
        close(listenFd_);
        listenFd_ = -1;
    }
    clientConnected_.store(false, std::memory_order_relaxed);
    clientHandshakeOk_.store(false, std::memory_order_relaxed);
    lastClientAckUs_.store(0, std::memory_order_relaxed);
    activeGen_.store(0, std::memory_order_relaxed);
}

AudioFrameClient::~AudioFrameClient() {
    setActive(false, nullptr);
}

void AudioFrameClient::setActive(bool active, Ps4Audio* targetAudio, uint16_t port) {
    port_.store(port, std::memory_order_relaxed);
    targetAudio_.store(targetAudio, std::memory_order_relaxed);

    if (active) {
        if (active_.exchange(true)) {
            return;
        }
        if (!worker_.start([this]() { runLoop(); }, 256u * 1024u)) {
            active_.store(false);
        }
    } else {
        active_.store(false);
        if (worker_.joinable()) {
            worker_.join();
        }
        connected_.store(false);
    }
}

void AudioFrameClient::runLoop() {
    std::vector<int16_t> pcmBuf;
    pcmBuf.reserve(kMaxGrainFrames * 2u);
    bool useLegacyPsak = false;

    while (active_.load(std::memory_order_relaxed)) {
        Ps4Audio* audio = targetAudio_.load(std::memory_order_relaxed);
        if (!audio || !audio->isRelayEligible()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }

        if (!setNonBlocking(fd)) {
            close(fd);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }

        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port_.load(std::memory_order_relaxed));
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

        int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        if (rc < 0) {
            if (errno != EINPROGRESS) {
                useLegacyPsak = false;
                close(fd);
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            timeval tv { 0, 300000 };
            rc = select(fd + 1, nullptr, &wfds, nullptr, &tv);
            if (rc <= 0) {
                useLegacyPsak = false;
                close(fd);
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
            int soErr = 0;
            socklen_t soLen = sizeof(soErr);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &soLen) < 0 || soErr != 0) {
                useLegacyPsak = false;
                close(fd);
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
        }

        int nodelay = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        int rcvBuf = 8192;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvBuf, sizeof(rcvBuf));

        // Tag this TCP connection with an isolated generation inside Ps4Audio (REL-1).
        const uint64_t relayGen = audio->beginRelaySession();
        uint64_t lastFrames = 0;
        uint64_t lastProgress = audio->playbackProgress();
        uint64_t lastLiveness = audio->playbackLiveness();
        bool receivedPcmSinceAck = false;
        uint64_t pendingPcmSinceUs = 0;
        bool sentFirstPsaf = false;
        bool psafConfirmed = false;
        bool receivedPktAfterFirstPsaf = false;
        uint64_t firstPsafUs = 0;
        bool serverClosedConn = false;
        if (!sendAckPacket(fd, kAudioAckIdleMagic, static_cast<uint32_t>(lastLiveness))) {
            audio->endRelaySession(relayGen);
            close(fd);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }
        uint64_t lastAckSentUs = defaultBridgeUs();

        connected_.store(true, std::memory_order_relaxed);
        PSC_LOG_INFO("AUD-IPC", useLegacyPsak
            ? "Connected to daemon audio relay (PSAK legacy mode)"
            : "Connected to daemon audio relay (PSAF active)");

        uint8_t hdrBytes[8] {};
        size_t hdrGot = 0;
        size_t bodyBytesExpected = 0;
        size_t bodyGot = 0;
        bool readingBody = false;

        while (active_.load(std::memory_order_relaxed)) {
            audio = targetAudio_.load(std::memory_order_relaxed);
            if (!audio || !audio->isRelayEligible()) {
                break;
            }
            if (!useLegacyPsak && audio->relaySessionDroppedFrames(relayGen) > 0) {
                // Backlog was discarded; reconnect cleanly so discarded frames are never reported as played (REL-1).
                break;
            }

            pollfd pfd {};
            pfd.fd = fd;
            pfd.events = POLLIN;
            const int prc = poll(&pfd, 1, 5);
            if (prc < 0 && errno != EINTR) {
                serverClosedConn = true;
                break;
            }
            if (prc > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                serverClosedConn = true;
                break;
            }

            bool fatal = false;
            if (prc > 0 && (pfd.revents & POLLIN) != 0) {
                while (active_.load(std::memory_order_relaxed)) {
                    if (!readingBody) {
                        const ssize_t n = recv(fd, hdrBytes + hdrGot, sizeof(hdrBytes) - hdrGot, 0);
                        if (n > 0) {
                            hdrGot += static_cast<size_t>(n);
                            if (hdrGot == sizeof(hdrBytes)) {
                                uint32_t hdr[2] {};
                                std::memcpy(hdr, hdrBytes, sizeof(hdr));
                                hdrGot = 0;
                                if (hdr[0] != kAudioPacketMagic || hdr[1] == 0 || hdr[1] > kMaxGrainFrames) {
                                    fatal = true;
                                    break;
                                }
                                const size_t sampleCount = static_cast<size_t>(hdr[1]) * 2u;
                                pcmBuf.resize(sampleCount);
                                bodyBytesExpected = sampleCount * sizeof(int16_t);
                                bodyGot = 0;
                                readingBody = true;
                            }
                            continue;
                        }
                        if (n == 0) {
                            serverClosedConn = true;
                            fatal = true;
                            break;
                        }
                        if (errno == EINTR) continue;
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        serverClosedConn = true;
                        fatal = true;
                        break;
                    } else {
                        uint8_t* dst = reinterpret_cast<uint8_t*>(pcmBuf.data());
                        const ssize_t n = recv(fd, dst + bodyGot, bodyBytesExpected - bodyGot, 0);
                        if (n > 0) {
                            bodyGot += static_cast<size_t>(n);
                            if (bodyGot == bodyBytesExpected) {
                                if (!audio->writeRelayStereoSamples(relayGen, pcmBuf.data(), pcmBuf.size())) {
                                    fatal = true;
                                    break;
                                }
                                if (hasNonZeroSample(pcmBuf.data(), pcmBuf.size()) && !receivedPcmSinceAck) {
                                    receivedPcmSinceAck = true;
                                    pendingPcmSinceUs = defaultBridgeUs();
                                }
                                if (sentFirstPsaf) {
                                    receivedPktAfterFirstPsaf = true;
                                }
                                readingBody = false;
                                bodyGot = 0;
                                bodyBytesExpected = 0;
                            }
                            continue;
                        }
                        if (n == 0) {
                            serverClosedConn = true;
                            fatal = true;
                            break;
                        }
                        if (errno == EINTR) continue;
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        serverClosedConn = true;
                        fatal = true;
                        break;
                    }
                }
            }
            if (fatal) {
                break;
            }

            const uint64_t curUs = defaultBridgeUs();
            if (!useLegacyPsak && sentFirstPsaf && !psafConfirmed && curUs >= firstPsafUs &&
                (curUs - firstPsafUs) >= 200000ULL) {
                psafConfirmed = true;
            }
            const uint64_t frames = audio->relaySessionFramesPlayed(relayGen);
            const uint64_t progress = audio->playbackProgress();
            const uint64_t liveness = audio->playbackLiveness();
            const bool activeAdvanced = useLegacyPsak ? (progress != lastProgress) : (frames != lastFrames);

            auto emitActiveAck = [&]() -> bool {
                if (useLegacyPsak) {
                    lastProgress = progress;
                    lastFrames = frames;
                    return sendAckPacket(fd, kAudioAckMagic, static_cast<uint32_t>(progress));
                }
                lastFrames = frames;
                lastProgress = progress;
                if (!sentFirstPsaf) {
                    sentFirstPsaf = true;
                    firstPsafUs = curUs;
                }
                return sendAckPacket(fd, kAudioAckFramesMagic, static_cast<uint32_t>(frames));
            };

            if (receivedPcmSinceAck && activeAdvanced) {
                receivedPcmSinceAck = false;
                pendingPcmSinceUs = 0;
                if (!emitActiveAck()) {
                    serverClosedConn = true;
                    break;
                }
                lastAckSentUs = curUs;
            } else if ((curUs - lastAckSentUs) >= kClientAckIntervalUs) {
                if (activeAdvanced) {
                    receivedPcmSinceAck = false;
                    pendingPcmSinceUs = 0;
                    if (!emitActiveAck()) {
                        serverClosedConn = true;
                        break;
                    }
                    lastAckSentUs = curUs;
                } else if (!receivedPcmSinceAck && liveness != lastLiveness) {
                    lastLiveness = liveness;
                    if (!sendAckPacket(fd, kAudioAckIdleMagic, static_cast<uint32_t>(liveness))) {
                        serverClosedConn = true;
                        break;
                    }
                    lastAckSentUs = curUs;
                } else if (receivedPcmSinceAck && pendingPcmSinceUs > 0 && curUs >= pendingPcmSinceUs &&
                           (curUs - pendingPcmSinceUs) < 60000ULL) {
                    // Grace window so fgAudio can finish a 512-frame VOICE grain before disconnecting.
                } else {
                    break;
                }
            }
        }

        if (Ps4Audio* endAud = targetAudio_.load(std::memory_order_relaxed)) {
            endAud->endRelaySession(relayGen);
        }
        connected_.store(false, std::memory_order_relaxed);
        close(fd);

        if (active_.load(std::memory_order_relaxed)) {
            if (!useLegacyPsak && !receivedPktAfterFirstPsaf && serverClosedConn &&
                sentFirstPsaf && !psafConfirmed && (defaultBridgeUs() - firstPsafUs) < 150000ULL) {
                useLegacyPsak = true;
                PSC_LOG_WARN("AUD-IPC", "Daemon rejected PSAF (old daemon installed); falling back to PSAK — reinstall daemon from [L3] Settings");
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }
    }
}

}  // namespace pscordia
