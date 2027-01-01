#pragma once

#include "pscordia/core/thread_util.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace pscordia {

class Ps4Audio;

/**
 * Phone-mic bridge server.
 *
 * Serves a small self-contained HTTPS page and accepts a WebSocket that carries
 * 48 kHz mono PCM16 captured from a phone browser's microphone. Incoming audio is
 * pushed into Ps4Audio's phone-mic ring, so the user can talk through their phone
 * (where Bluetooth / AirPods work) while the PS4 streams via Go Live -- all on a
 * single Discord account.
 *
 * HTTPS is mandatory because browsers only expose getUserMedia() on a secure
 * origin; the server uses a self-signed certificate generated once at runtime and
 * cached under /data/pscordia. The user accepts the certificate warning once on
 * their phone.
 *
 * The server is fully isolated and fail-safe: if it cannot bind, generate a
 * certificate, or handshake, it simply disables itself and logs the reason. It
 * never blocks or crashes the daemon.
 */
class PhoneMicServer {
public:
    PhoneMicServer();
    ~PhoneMicServer();

    PhoneMicServer(const PhoneMicServer&) = delete;
    PhoneMicServer& operator=(const PhoneMicServer&) = delete;

    // Starts the accept loop on its own thread. Returns false if startup failed
    // (the daemon continues normally). `audio` must outlive this server.
    bool start(Ps4Audio& audio, uint16_t port);
    void stop();

    bool isRunning() const { return running_.load(std::memory_order_acquire); }

private:
    void acceptLoop();
    void runWebSocket(void* sslPtr);
    bool readExact(void* sslPtr, unsigned char* dst, size_t len);

    struct Impl;
    std::unique_ptr<Impl> impl_;
    Ps4Audio* audio_ = nullptr;
    uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    LargeStackThread thread_;
};

}  // namespace pscordia
