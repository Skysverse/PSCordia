#include "pscordia/core/config.hpp"

#include <cerrno>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sys/stat.h>

namespace pscordia {

namespace {

bool fileIsRegular(const char* path) {
    struct stat st {};
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

AudioOutPortPreference parseOutputPort(const std::string& s) {
    if (s == "bgm" || s == "BGM") {
        return AudioOutPortPreference::Bgm;
    }
    if (s == "main" || s == "MAIN") {
        return AudioOutPortPreference::Main;
    }
    if (s == "voice" || s == "VOICE") {
        return AudioOutPortPreference::Voice;
    }
    if (s == "personal" || s == "PERSONAL") {
        return AudioOutPortPreference::Personal;
    }
    if (s == "aux" || s == "AUX") {
        return AudioOutPortPreference::Aux;
    }
    return AudioOutPortPreference::Voice;
}

}  // namespace

const char* audioOutPortToString(AudioOutPortPreference port) {
    switch (port) {
        case AudioOutPortPreference::Main:     return "main";
        case AudioOutPortPreference::Bgm:      return "bgm";
        case AudioOutPortPreference::Voice:    return "voice";
        case AudioOutPortPreference::Personal: return "personal";
        case AudioOutPortPreference::Aux:      return "aux";
    }
    return "voice";
}

const char* uiThemeToString(UiTheme theme) {
    switch (theme) {
        case UiTheme::Blurple:  return "blurple";
        case UiTheme::Midnight: return "midnight";
        case UiTheme::PsBlue:   return "psblue";
        case UiTheme::Emerald:  return "emerald";
        case UiTheme::Crimson:  return "crimson";
    }
    return "blurple";
}

UiTheme parseUiTheme(const std::string& s) {
    if (s == "midnight" || s == "MIDNIGHT") return UiTheme::Midnight;
    if (s == "psblue" || s == "PSBLUE" || s == "ps4") return UiTheme::PsBlue;
    if (s == "emerald" || s == "EMERALD" || s == "mint") return UiTheme::Emerald;
    if (s == "crimson" || s == "CRIMSON" || s == "red") return UiTheme::Crimson;
    return UiTheme::Blurple;
}

const char* streamQualityToString(StreamQualityPreset preset) {
    switch (preset) {
        case StreamQualityPreset::Balanced720p60:     return "720p60";
        case StreamQualityPreset::LowBandwidth720p60: return "720p60_low";
        case StreamQualityPreset::Smooth540p60:       return "540p60";
        case StreamQualityPreset::Pro1080p60:         return "1080p60";
    }
    return "720p60";
}

StreamQualityPreset parseStreamQuality(const std::string& s) {
    if (s == "720p60_low" || s == "720p_low" || s == "low") return StreamQualityPreset::LowBandwidth720p60;
    if (s == "540p60" || s == "540p") return StreamQualityPreset::Smooth540p60;
    if (s == "1080p60" || s == "1080p" || s == "pro") return StreamQualityPreset::Pro1080p60;
    return StreamQualityPreset::Balanced720p60;
}

void resolveStreamQualityParams(StreamQualityPreset preset, int& outWidth, int& outHeight, int& outFps, int& outBitrateKbps) {
    switch (preset) {
        case StreamQualityPreset::LowBandwidth720p60:
            outWidth = 1280; outHeight = 720; outFps = 60; outBitrateKbps = 2500; return;
        case StreamQualityPreset::Smooth540p60:
            outWidth = 960; outHeight = 540; outFps = 60; outBitrateKbps = 2000; return;
        case StreamQualityPreset::Pro1080p60:
            outWidth = 1920; outHeight = 1080; outFps = 60; outBitrateKbps = 6000; return;
        case StreamQualityPreset::Balanced720p60:
        default:
            outWidth = 1280; outHeight = 720; outFps = 60; outBitrateKbps = 4500; return;
    }
}

bool ensureDataDirectory(const std::string& dirPath) {
    struct stat st {};
    if (stat(dirPath.c_str(), &st) == 0) {
        return S_ISDIR(st.st_mode);
    }
    if (mkdir(dirPath.c_str(), 0777) == 0) {
        return true;
    }
    return errno == EEXIST;
}

std::string resolveCaBundlePath() {
    if (fileIsRegular(kDefaultDataCaBundlePath)) {
        return kDefaultDataCaBundlePath;
    }
    if (fileIsRegular(kDefaultAppCaBundlePath)) {
        return kDefaultAppCaBundlePath;
    }
    return {};
}

bool loadConfig(const std::string& path, AppConfig& outConfig, std::string& outError) {
    outError.clear();

    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        ensureDataDirectory(path.substr(0, slash));
    }

    std::ifstream file(path);
    if (!file.is_open()) {
        outError = "No se encontro " + path + ". Copia config.example.json via FTP con tu token.";
        return false;
    }

    nlohmann::json j;
    try {
        file >> j;
    } catch (const std::exception& ex) {
        outError = std::string("JSON invalido en config.json: ") + ex.what();
        return false;
    }

    if (!j.is_object()) {
        outError = "config.json debe ser un objeto JSON.";
        return false;
    }

    outConfig.token = j.value("token", "");
    auto isTokTrim = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"' || c == '\'';
    };
    while (!outConfig.token.empty() && isTokTrim(static_cast<unsigned char>(outConfig.token.front()))) {
        outConfig.token.erase(outConfig.token.begin());
    }
    while (!outConfig.token.empty() && isTokTrim(static_cast<unsigned char>(outConfig.token.back()))) {
        outConfig.token.pop_back();
    }
    if (outConfig.token.empty() || outConfig.token == "PUT_YOUR_DISCORD_TOKEN_HERE") {
        outError = "Token vacio o de ejemplo en " + path + ". Configura tu token real.";
        return false;
    }

    const std::string typeStr = j.value("account_type", "user");
    if (typeStr == "bot" || typeStr == "Bot") {
        outConfig.accountType = AccountType::Bot;
    } else if (typeStr == "user" || typeStr == "User") {
        outConfig.accountType = AccountType::User;
    } else {
        outError = "account_type invalido ('" + typeStr + "'). Usa 'user' o 'bot'.";
        return false;
    }

    outConfig.clientBuildNumber = j.value("client_build_number", 480000);
    if (outConfig.accountType == AccountType::User && outConfig.clientBuildNumber < 420000) {
        outConfig.clientBuildNumber = 480000;
    }
    outConfig.userAgent = j.value("user_agent", "");
    outConfig.locale = j.value("locale", "en-US");
    if (j.contains("ui_language") && j["ui_language"].is_string()) {
        const std::string lang = j["ui_language"].get<std::string>();
        outConfig.uiLanguage = (lang == "es" || lang == "ES" || lang == "es-ES") ? "es" : "en";
    } else {
        outConfig.uiLanguage = (outConfig.locale.rfind("es", 0) == 0) ? "es" : "en";
    }
    outConfig.uiTheme = parseUiTheme(j.value("ui_theme", "blurple"));
    outConfig.autoOpenStage = j.value("auto_open_stage", true);
    outConfig.notificationsEnabled = j.value("notifications_enabled", true);
    const std::string defaultGw = (outConfig.accountType == AccountType::Bot)
        ? "wss://gateway.discord.gg/?v=10&encoding=json"
        : "wss://gateway.discord.gg/?v=9&encoding=json";
    const std::string defaultRest = (outConfig.accountType == AccountType::Bot)
        ? "https://discord.com/api/v10"
        : "https://discord.com/api/v9";
    outConfig.gatewayUrl = j.value("gateway_url", defaultGw);
    outConfig.restBaseUrl = j.value("rest_base_url", defaultRest);
    outConfig.proxyUrl = j.value("proxy_url", "");
    if (outConfig.accountType == AccountType::User &&
        outConfig.gatewayUrl == "wss://gateway.discord.gg/?v=10&encoding=json") {
        outConfig.gatewayUrl = "wss://gateway.discord.gg/?v=9&encoding=json";
    }
    if (outConfig.accountType == AccountType::User &&
        outConfig.restBaseUrl == "https://discord.com/api/v10") {
        outConfig.restBaseUrl = "https://discord.com/api/v9";
    }
    outConfig.ipcPort = static_cast<uint16_t>(j.value("ipc_port", 41907));
    outConfig.verifyTls = j.value("verify_tls", true);
    outConfig.logToFile = j.value("log_to_file", true);

    if (j.contains("audio") && j["audio"].is_object()) {
        const auto& a = j["audio"];
        outConfig.audio.outputPort = parseOutputPort(a.value("output_port", "voice"));
        outConfig.audio.inputGain = a.value("input_gain", 1.0f);
        outConfig.audio.outputVolume = a.value("output_volume", 1.0f);
        outConfig.audio.vadThreshold = a.value("vad_threshold", 0.022f);
        outConfig.audio.startMuted = a.value("start_muted", false);
    }

    if (j.contains("stream") && j["stream"].is_object()) {
        const auto& st = j["stream"];
        outConfig.stream.quality = parseStreamQuality(st.value("quality", "720p60"));
        outConfig.stream.externalSourceUrl = st.value("external_source_url", "");
    }

    if (j.contains("phone_mic") && j["phone_mic"].is_object()) {
        const auto& pm = j["phone_mic"];
        outConfig.phoneMic.enabled = pm.value("enabled", true);
        const int port = pm.value("port", 8765);
        if (port >= 1 && port <= 65535) {
            outConfig.phoneMic.port = static_cast<uint16_t>(port);
        }
    }

    return true;
}

bool loadConfigWithFallback(AppConfig& outConfig, std::string& outLoadedPath, std::string& outError) {
    ensureDataDirectory(kDefaultDataDir);
    if (fileIsRegular(kDefaultConfigPath)) {
        outLoadedPath = kDefaultConfigPath;
        return loadConfig(kDefaultConfigPath, outConfig, outError);
    }
    if (fileIsRegular(kAltCaseConfigPath)) {
        outLoadedPath = kAltCaseConfigPath;
        return loadConfig(kAltCaseConfigPath, outConfig, outError);
    }
    if (fileIsRegular(kFallbackConfigPath)) {
        outLoadedPath = kFallbackConfigPath;
        return loadConfig(kFallbackConfigPath, outConfig, outError);
    }
    outLoadedPath = kDefaultConfigPath;
    return loadConfig(kDefaultConfigPath, outConfig, outError);
}

bool saveConfig(const std::string& path, const AppConfig& config, std::string& outError) {
    outError.clear();
    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        ensureDataDirectory(path.substr(0, slash));
    }

    nlohmann::json j = {
        {"token", config.token},
        {"account_type", config.accountType == AccountType::Bot ? "bot" : "user"},
        {"client_build_number", config.clientBuildNumber},
        {"user_agent", config.userAgent},
        {"locale", config.locale},
        {"ui_language", config.uiLanguage == "es" ? "es" : "en"},
        {"ui_theme", uiThemeToString(config.uiTheme)},
        {"auto_open_stage", config.autoOpenStage},
        {"notifications_enabled", config.notificationsEnabled},
        {"gateway_url", config.gatewayUrl},
        {"rest_base_url", config.restBaseUrl},
        {"proxy_url", config.proxyUrl},
        {"ipc_port", config.ipcPort},
        {"verify_tls", config.verifyTls},
        {"log_to_file", config.logToFile},
        {"audio", {
            {"output_port", audioOutPortToString(config.audio.outputPort)},
            {"input_gain", config.audio.inputGain},
            {"output_volume", config.audio.outputVolume},
            {"vad_threshold", config.audio.vadThreshold},
            {"start_muted", config.audio.startMuted}
        }},
        {"stream", {
            {"quality", streamQualityToString(config.stream.quality)},
            {"external_source_url", config.stream.externalSourceUrl}
        }},
        {"phone_mic", {
            {"enabled", config.phoneMic.enabled},
            {"port", config.phoneMic.port}
        }}
    };

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        outError = "Could not write " + path;
        return false;
    }
    file << j.dump(2) << "\n";
    if (!file.good()) {
        outError = "Write error saving " + path;
        return false;
    }
    return true;
}

}  // namespace pscordia
