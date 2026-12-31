#pragma once

#include "pscordia/core/config.hpp"
#include "pscordia/discord/remote_auth.hpp"
#include "pscordia/ipc/ipc_protocol.hpp"
#include "pscordia/ipc/video_frame_bridge.hpp"
#include "pscordia/ui/avatar_cache.hpp"
#include "pscordia/ui/chat_image_cache.hpp"

#include <SDL.h>
#include <SDL_ttf.h>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace pscordia {

enum class UiPane {
    Guilds = 0,
    Channels = 1,
    Messages = 2
};

struct UiViewState {
    bool daemonConnected = false;
    bool daemonIsExternal = false;
    bool daemonOutdated = false;
    bool daemonNewer = false;
    bool confirmDowngradeArmed = false;
    bool hasValidSnapshot = false;
    bool installPendingRestart = false;
    bool installedDuringThisUiRun = false;
    std::string installedOnInstanceId;
    std::string installedReceiptVersion;
    DaemonStateSnapshot snapshot;
    UiPane activePane = UiPane::Guilds;
    // Rail index 0 = Direct Messages (@me); indices 1..N = snapshot.guilds[0..N-1]
    int selectedGuildIdx = 0;
    int selectedChannelIdx = 0;
    int messageScrollOffset = 0;
    bool showLogOverlay = false;
    bool showStreamOverlay = false;
    bool showSettingsOverlay = false;
    bool showQrLoginOverlay = false;
    RemoteAuthSnapshot qrAuth;
    // Direct Email + Password (+ 2FA) login state inside the login modal (never written to disk)
    std::string loginEmail;
    std::string loginPassword;
    std::string loginMfaTicket;
    std::string loginStatusText;
    bool loginStatusIsError = false;
    bool loginBusy = false;

    int selectedSettingIdx = 0;
    bool uiSpanish = false;
    UiTheme uiTheme = UiTheme::Blurple;
    bool showMembersPanel = true;
    bool autoOpenStage = true;
    bool notificationsEnabled = true;
    AudioOutPortPreference audioOutputPort = AudioOutPortPreference::Personal;
    StreamQualityPreset streamQuality = StreamQualityPreset::Balanced720p60;
    bool startMuted = false;
    std::string settingsNotice;
    bool settingsNoticeIsError = false;
    bool voiceStageMode = false;
    bool spotlightMode = false;
    int selectedStreamIdx = 0;
    int selectedParticipantIdx = 0;
    int stagePage = 0;
    bool watchingStreamRequested = false;
    bool watchingVideo = false;
    uint32_t videoW = 0;
    uint32_t videoH = 0;
    std::string bannerError;
    // Deterministic overrides used only by the host showcase renderer
    float demoAnimTimeOverride = -1.0f;
    float demoOverlayFadeOverride = -1.0f;
};

class AppUi {
public:
    static constexpr int kWidth = 1920;
    static constexpr int kHeight = 1080;

    AppUi() = default;
    ~AppUi();

    AppUi(const AppUi&) = delete;
    AppUi& operator=(const AppUi&) = delete;

    bool init(const std::string& fontPath, const std::string& logoBmpPath);
    void shutdown();

    void updateVideoFrame(const Yuv420Frame& frame);
    void render(const UiViewState& state,
                const AvatarCache* avatars = nullptr,
                const ChatImageCache* chatImages = nullptr);
    bool saveScreenshotBmp(const std::string& path) const;
    SDL_Renderer* renderer() const { return renderer_; }

private:
    void drawRect(int x, int y, int w, int h, SDL_Color color);
    void drawRoundedRect(int x, int y, int w, int h, int radius, SDL_Color color);
    void drawRoundedOutline(int x, int y, int w, int h, int radius, SDL_Color color);
    void drawOutline(int x, int y, int w, int h, SDL_Color color);
    void drawThickOutline(int x, int y, int w, int h, int thickness, SDL_Color color);
    void drawFilledCircle(int cx, int cy, int radius, SDL_Color color);
    void drawCircleOutline(int cx, int cy, int radius, SDL_Color color);
    void drawSpeakerIcon(int x, int y, SDL_Color color);
    void drawHashIcon(int x, int y, SDL_Color color);
    void drawMicIcon(int x, int y, bool muted, SDL_Color color);
    void drawGearIcon(int x, int y, SDL_Color color);
    void drawBadge(int x, int y, int w, int h, SDL_Color bg, SDL_Color border,
                   const std::string& label, SDL_Color fg);
    void drawText(const std::string& text, int x, int y, SDL_Color color, TTF_Font* font, int maxW = 0);
    int measureTextWidth(const std::string& text, TTF_Font* font);

    void renderMembersPanel(const UiViewState& state, const AvatarCache* avatars,
                            int panelX, int panelW, int topY, int bottomY);
    void renderSpotlight(const UiViewState& state);
    void renderVoiceStageGrid(const UiViewState& state, const AvatarCache* avatars);
    void renderSettingsOverlay(const UiViewState& state);
    void renderQrLoginOverlay(const UiViewState& state);
    void renderOverlays(const UiViewState& state);

    struct CachedTextEntry {
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
        uint64_t lastFrame = 0;
    };

    void createCircleTexture();
    void clearTextCache();
    const CachedTextEntry* getOrCreateText(const std::string& text, TTF_Font* font, SDL_Color color, int maxW);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    TTF_Font* fontSmall_ = nullptr;
    TTF_Font* fontRegular_ = nullptr;
    TTF_Font* fontTitle_ = nullptr;
    SDL_Texture* logoTex_ = nullptr;
    SDL_Texture* circleTex_ = nullptr;
    SDL_Texture* videoTex_ = nullptr;
    int videoTexW_ = 0;
    int videoTexH_ = 0;
    std::unordered_map<std::string, CachedTextEntry> textCache_;
    uint64_t renderFrameIdx_ = 0;

    // 60fps UI animation state
    float animTime_ = 0.0f;
    float animGuildY_ = 0.0f;
    float animChanY_ = 0.0f;
    bool animInitialized_ = false;
    float smoothMicRms_ = 0.0f;
    float smoothRxRms_ = 0.0f;
    float overlayFade_ = 0.0f;
    bool lastHadOverlay_ = false;
};

}  // namespace pscordia
