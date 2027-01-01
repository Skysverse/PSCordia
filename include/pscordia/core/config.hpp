#pragma once

#include <cstdint>
#include <string>

namespace pscordia {

enum class AccountType {
    User,
    Bot
};

enum class AudioOutPortPreference : int32_t {
    Main = 0,
    Bgm = 1,
    Voice = 2,
    Personal = 3,
    Aux = 127
};

enum class UiTheme : int32_t {
    Blurple = 0,
    Midnight = 1,
    PsBlue = 2,
    Emerald = 3,
    Crimson = 4
};

enum class StreamQualityPreset : int32_t {
    Balanced720p60 = 0,     // 1280x720 @ 60fps, 4500 kbps (default)
    LowBandwidth720p60 = 1, // 1280x720 @ 60fps, 2500 kbps
    Smooth540p60 = 2,       // 960x540  @ 60fps, 2000 kbps
    Pro1080p60 = 3          // 1920x1080 @ 60fps, 6000 kbps (PS4 Pro NeoMode; auto-falls back to 720p60 on Base/Slim)
};

struct StreamConfig {
    StreamQualityPreset quality = StreamQualityPreset::Balanced720p60;
    std::string externalSourceUrl;  // Optional: e.g. "http://127.0.0.1:8080/video.h264"
};

struct AudioConfig {
    AudioOutPortPreference outputPort = AudioOutPortPreference::Voice;
    float inputGain = 1.0f;
    float outputVolume = 1.0f;
    float vadThreshold = 0.022f;
    bool startMuted = false;
};

// Phone-mic bridge: use a phone browser (where Bluetooth/AirPods work) as the voice mic
// while the PS4 streams. The daemon serves a small HTTPS page and ingests 48 kHz mono
// PCM16 over a WebSocket. HTTPS (self-signed) is required because browsers only grant
// microphone access on a secure origin.
struct PhoneMicConfig {
    bool enabled = true;
    uint16_t port = 8765;
};

struct AppConfig {
    std::string token;
    AccountType accountType = AccountType::User;
    int clientBuildNumber = 480000;
    std::string userAgent;  // Optional: mirrored from phone/PC browser via Wi-Fi QR setup
    std::string locale = "en-US";
    std::string uiLanguage = "en";
    UiTheme uiTheme = UiTheme::Blurple;
    bool autoOpenStage = true;
    bool notificationsEnabled = true;
    std::string gatewayUrl = "wss://gateway.discord.gg/?v=9&encoding=json";
    std::string restBaseUrl = "https://discord.com/api/v9";
    std::string proxyUrl;   // Optional HTTP/SOCKS5 proxy (e.g. "http://192.168.1.50:8080") for blocked regions
    uint16_t ipcPort = 41907;
    bool verifyTls = true;
    bool logToFile = true;
    AudioConfig audio;
    StreamConfig stream;
    PhoneMicConfig phoneMic;
};

constexpr const char* kDefaultDataDir = "/data/pscordia";
constexpr const char* kDefaultConfigPath = "/data/pscordia/config.json";
constexpr const char* kAltCaseConfigPath = "/data/PSCordia/config.json";
constexpr const char* kFallbackConfigPath = "/data/ps4discord/config.json";
constexpr const char* kDefaultDataCaBundlePath = "/data/pscordia/cacert.pem";
constexpr const char* kDefaultAppCaBundlePath = "/app0/assets/cacert.pem";
constexpr const char* kDefaultFontPath = "/app0/assets/fonts/DejaVuSans.ttf";
constexpr const char* kDefaultLogoBmpPath = "/app0/assets/logo.bmp";
constexpr const char* kDefaultDaemonLogPath = "/data/pscordia/pscordiad.log";
constexpr const char* kDefaultUiLogPath = "/data/pscordia/pscordia_ui.log";

const char* audioOutPortToString(AudioOutPortPreference port);
const char* uiThemeToString(UiTheme theme);
UiTheme parseUiTheme(const std::string& s);
const char* streamQualityToString(StreamQualityPreset preset);
StreamQualityPreset parseStreamQuality(const std::string& s);
void resolveStreamQualityParams(StreamQualityPreset preset, int& outWidth, int& outHeight, int& outFps, int& outBitrateKbps);
bool loadConfig(const std::string& path, AppConfig& outConfig, std::string& outError);
bool loadConfigWithFallback(AppConfig& outConfig, std::string& outLoadedPath, std::string& outError);
bool saveConfig(const std::string& path, const AppConfig& config, std::string& outError);
bool ensureDataDirectory(const std::string& dirPath);
std::string resolveCaBundlePath();

}  // namespace pscordia
