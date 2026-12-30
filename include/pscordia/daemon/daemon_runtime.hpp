#pragma once

#include "pscordia/core/thread_util.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace pscordia {

/**
 * Núcleo reutilizable del daemon de PSCordia (Gateway v10, REST, VoiceEngine, DAVE, Audio, IPC).
 * Puede ejecutarse tanto dentro de un proceso daemon independiente (pscordiad / plugin SceShellUI)
 * como embebido en segundo plano dentro de PSCordia.pkg si no hay daemon externo escuchando.
 */
class DaemonRuntime {
public:
    DaemonRuntime() = default;
    ~DaemonRuntime();

    DaemonRuntime(const DaemonRuntime&) = delete;
    DaemonRuntime& operator=(const DaemonRuntime&) = delete;

    bool start(int32_t userId, bool manageAudio = true, bool isEmbedded = false, uint16_t ipcPortOverride = 0);
    void stop();
    bool isRunning() const { return running_.load(std::memory_order_acquire); }

private:
    void runLoop();

    std::mutex lifecycleMutex_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> running_{false};
    int32_t userId_ = 0;
    bool manageAudio_ = true;
    bool isEmbedded_ = false;
    uint16_t ipcPortOverride_ = 0;
    LargeStackThread worker_;
};

}  // namespace pscordia
