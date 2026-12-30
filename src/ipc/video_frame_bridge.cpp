#include "pscordia/ipc/video_frame_bridge.hpp"
#include "pscordia/core/logger.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace pscordia {

namespace {

constexpr size_t kMaxQueuedPackets = 16;
constexpr size_t kMaxSingleFrameBytes = 384u * 1024u;
constexpr size_t kMaxTotalQueuedBytes = 1536u * 1024u;
constexpr int kSendBudgetMs = 80;

bool setNonBlocking(int fd) {
    const int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) {
        return false;
    }
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
}

bool sendExact(int fd, const uint8_t* data, size_t len, const std::atomic<bool>& running) {
    size_t sent = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kSendBudgetMs);
    while (sent < len) {
        if (!running.load(std::memory_order_acquire)) {
            return false;
        }
#ifdef MSG_NOSIGNAL
        const ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
#else
        const ssize_t n = send(fd, data + sent, len - sent, 0);
#endif
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                return false;
            }
            const auto remMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            const int waitMs = static_cast<int>(std::max<int64_t>(1, std::min<int64_t>(remMs, 10)));
            pollfd pfd {};
            pfd.fd = fd;
            pfd.events = POLLOUT;
            const int prc = poll(&pfd, 1, waitMs);
            if (prc < 0 && errno != EINTR) {
                return false;
            }
            if (prc > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                return false;
            }
            continue;
        }
        return false;
    }
    return true;
}

}  // namespace

VideoFrameServer::~VideoFrameServer() {
    stop();
}

bool VideoFrameServer::start(uint16_t port) {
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

    listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) {
        running_.store(false, std::memory_order_release);
        return false;
    }

    int opt = 1;
    setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (!setNonBlocking(listenFd_)) {
        close(listenFd_);
        listenFd_ = -1;
        running_.store(false, std::memory_order_release);
        return false;
    }

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || listen(listenFd_, 2) < 0) {
        close(listenFd_);
        listenFd_ = -1;
        running_.store(false, std::memory_order_release);
        return false;
    }

    socklen_t addrLen = sizeof(addr);
    if (getsockname(listenFd_, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0) {
        port_.store(ntohs(addr.sin_port), std::memory_order_relaxed);
    }

    if (!worker_.start([this]() { runLoop(); }, 256u * 1024u)) {
        close(listenFd_);
        listenFd_ = -1;
        running_.store(false, std::memory_order_release);
        return false;
    }
    PSC_LOG_INFO("VID-IPC", "VideoFrameServer listening on 127.0.0.1:" + std::to_string(port_.load(std::memory_order_relaxed)));
    return true;
}

void VideoFrameServer::stop() {
    running_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
    if (listenFd_ >= 0) {
        close(listenFd_);
        listenFd_ = -1;
    }
    clientConnected_.store(false);
    std::lock_guard<std::mutex> lock(queueMutex_);
    queue_.clear();
}

void VideoFrameServer::publishCompressedFrame(uint32_t codecId, const uint8_t* data, size_t len) {
    if (!data || len == 0 || len > kMaxSingleFrameBytes || !running_.load(std::memory_order_relaxed)) {
        return;
    }
    if (!clientConnected_.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queue_.clear();
        return;
    }

    std::lock_guard<std::mutex> lock(queueMutex_);
    size_t queuedBytes = 0;
    for (const auto& q : queue_) {
        queuedBytes += q.data.size();
    }
    while (!queue_.empty() && (queue_.size() >= kMaxQueuedPackets || (queuedBytes + len) > kMaxTotalQueuedBytes)) {
        queuedBytes -= queue_.front().data.size();
        queue_.pop_front();
    }
    EncodedVideoPacket pkt;
    pkt.codecId = codecId;
    pkt.data.assign(data, data + len);
    queue_.push_back(std::move(pkt));
}

void VideoFrameServer::runLoop() {
    int clientFd = -1;

    while (running_.load(std::memory_order_relaxed)) {
        if (listenFd_ >= 0) {
            const int newFd = accept(listenFd_, nullptr, nullptr);
            if (newFd >= 0) {
                if (!setNonBlocking(newFd)) {
                    close(newFd);
                } else {
                    if (clientFd >= 0) {
                        close(clientFd);
                    }
                    clientFd = newFd;
                    int nodelay = 1;
                    setsockopt(clientFd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
#ifdef SO_NOSIGPIPE
                    setsockopt(clientFd, SOL_SOCKET, SO_NOSIGPIPE, &nodelay, sizeof(nodelay));
#endif
                    clientConnected_.store(true, std::memory_order_relaxed);
                    PSC_LOG_INFO("VID-IPC", "Video UI client connected");
                }
            }
        }

        if (clientFd < 0) {
            clientConnected_.store(false, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        EncodedVideoPacket pkt;
        bool hasPkt = false;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (!queue_.empty()) {
                pkt = std::move(queue_.front());
                queue_.pop_front();
                hasPkt = true;
            }
        }

        if (!hasPkt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }

        const uint32_t hdr[3] {
            kVideoPacketMagic,
            pkt.codecId,
            static_cast<uint32_t>(pkt.data.size())
        };
        const bool ok = sendExact(clientFd, reinterpret_cast<const uint8_t*>(hdr), sizeof(hdr), running_) &&
                        sendExact(clientFd, pkt.data.data(), pkt.data.size(), running_);
        if (!ok) {
            close(clientFd);
            clientFd = -1;
            clientConnected_.store(false, std::memory_order_relaxed);
        }
    }

    clientConnected_.store(false, std::memory_order_relaxed);
    if (clientFd >= 0) {
        close(clientFd);
    }
}

}  // namespace pscordia
