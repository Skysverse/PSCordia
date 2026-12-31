#include "pscordia/ui/app_ui.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/ui/chat_image_util.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>
#include <vector>

namespace pscordia {

namespace {

struct UiPalette {
    SDL_Color rail;
    SDL_Color sidebar;
    SDL_Color userBar;
    SDL_Color chat;
    SDL_Color membersBg;
    SDL_Color input;
    SDL_Color hover;
    SDL_Color modalBg;
    SDL_Color card;
    SDL_Color stageBg;
    SDL_Color stageCard;
    SDL_Color divider;
    SDL_Color hairline;
    SDL_Color accent;
    SDL_Color accentSoft;
    SDL_Color accentText;
};

constexpr SDL_Color kColGreen       { 35, 165, 90, 255 };   // #23a55a
constexpr SDL_Color kColGreenSoft   { 26, 62, 42, 255 };
constexpr SDL_Color kColRed         { 218, 55, 60, 255 };   // #da373c
constexpr SDL_Color kColRedSoft     { 78, 28, 32, 255 };
constexpr SDL_Color kColYellow      { 240, 178, 50, 255 };  // #f0b232
constexpr SDL_Color kColYellowSoft  { 68, 54, 24, 255 };

constexpr SDL_Color kColText        { 242, 243, 245, 255 }; // #f2f3f5
constexpr SDL_Color kColBody        { 219, 222, 225, 255 }; // #dbdee1
constexpr SDL_Color kColMuted       { 148, 155, 164, 255 }; // #949ba4
constexpr SDL_Color kColSubtle      { 114, 118, 125, 255 }; // #72767d

UiPalette paletteForTheme(UiTheme theme) {
    switch (theme) {
        case UiTheme::Midnight:
            return {
                { 10, 11, 14, 255 },    // rail
                { 17, 19, 24, 255 },    // sidebar
                { 13, 15, 20, 255 },    // userBar
                { 22, 24, 32, 255 },    // chat
                { 17, 19, 24, 255 },    // membersBg
                { 30, 33, 44, 255 },    // input
                { 38, 42, 56, 255 },    // hover
                { 19, 21, 28, 255 },    // modalBg
                { 26, 29, 38, 255 },    // card
                { 8, 9, 12, 255 },      // stageBg
                { 18, 20, 27, 255 },    // stageCard
                { 42, 46, 60, 255 },    // divider
                { 10, 11, 14, 255 },    // hairline
                { 108, 123, 255, 255 }, // accent
                { 36, 44, 88, 255 },    // accentSoft
                { 196, 204, 255, 255 }  // accentText
            };
        case UiTheme::PsBlue:
            return {
                { 14, 21, 34, 255 },    // rail
                { 21, 32, 51, 255 },    // sidebar
                { 16, 25, 41, 255 },    // userBar
                { 26, 39, 61, 255 },    // chat
                { 20, 30, 48, 255 },    // membersBg
                { 34, 50, 77, 255 },    // input
                { 42, 62, 94, 255 },    // hover
                { 21, 32, 51, 255 },    // modalBg
                { 16, 25, 41, 255 },    // card
                { 10, 16, 28, 255 },    // stageBg
                { 19, 30, 48, 255 },    // stageCard
                { 46, 66, 98, 255 },    // divider
                { 12, 18, 30, 255 },    // hairline
                { 0, 118, 224, 255 },   // accent (PlayStation Blue)
                { 18, 56, 98, 255 },    // accentSoft
                { 152, 208, 255, 255 }  // accentText
            };
        case UiTheme::Emerald:
            return {
                { 17, 26, 24, 255 },    // rail
                { 24, 36, 33, 255 },    // sidebar
                { 19, 29, 26, 255 },    // userBar
                { 29, 43, 40, 255 },    // chat
                { 23, 35, 32, 255 },    // membersBg
                { 36, 54, 50, 255 },    // input
                { 44, 66, 60, 255 },    // hover
                { 24, 36, 33, 255 },    // modalBg
                { 19, 29, 26, 255 },    // card
                { 12, 19, 17, 255 },    // stageBg
                { 21, 32, 29, 255 },    // stageCard
                { 48, 70, 64, 255 },    // divider
                { 14, 21, 19, 255 },    // hairline
                { 31, 184, 120, 255 },  // accent
                { 22, 68, 52, 255 },    // accentSoft
                { 158, 242, 202, 255 }  // accentText
            };
        case UiTheme::Crimson:
            return {
                { 22, 18, 21, 255 },    // rail
                { 32, 26, 31, 255 },    // sidebar
                { 26, 21, 25, 255 },    // userBar
                { 39, 32, 38, 255 },    // chat
                { 31, 25, 30, 255 },    // membersBg
                { 50, 40, 48, 255 },    // input
                { 62, 48, 58, 255 },    // hover
                { 32, 26, 31, 255 },    // modalBg
                { 26, 21, 25, 255 },    // card
                { 15, 12, 15, 255 },    // stageBg
                { 28, 22, 27, 255 },    // stageCard
                { 70, 56, 66, 255 },    // divider
                { 18, 14, 17, 255 },    // hairline
                { 229, 72, 77, 255 },   // accent
                { 82, 32, 36, 255 },    // accentSoft
                { 255, 180, 184, 255 }  // accentText
            };
        case UiTheme::Blurple:
        default:
            return {
                { 30, 31, 34, 255 },    // #1e1f22 rail
                { 43, 45, 49, 255 },    // #2b2d31 sidebar
                { 35, 36, 40, 255 },    // #232428 userBar
                { 49, 51, 56, 255 },    // #313338 chat
                { 43, 45, 49, 255 },    // #2b2d31 membersBg
                { 56, 58, 64, 255 },    // #383a40 input
                { 64, 66, 73, 255 },    // #404249 hover
                { 43, 45, 49, 255 },    // #2b2d31 modalBg
                { 35, 36, 40, 255 },    // #232428 card
                { 20, 21, 24, 255 },    // #141518 stageBg
                { 35, 36, 40, 255 },    // #232428 stageCard
                { 59, 61, 68, 255 },    // #3b3d44 divider
                { 31, 32, 35, 255 },    // #1f2023 hairline
                { 88, 101, 242, 255 },  // #5865f2 blurple
                { 55, 62, 118, 255 },   // accentSoft
                { 181, 189, 255, 255 }  // accentText
            };
    }
}

const char* themeDisplayName(UiTheme theme, bool es) {
    switch (theme) {
        case UiTheme::Blurple:  return "Discord Dark";
        case UiTheme::Midnight: return "Midnight OLED";
        case UiTheme::PsBlue:   return es ? "Azul PlayStation" : "PS4 Blue";
        case UiTheme::Emerald:  return es ? "Menta Esmeralda" : "Emerald Mint";
        case UiTheme::Crimson:  return es ? "Carmesi Obsidiana" : "Crimson Obsidian";
    }
    return "Discord Dark";
}

inline const char* tr(bool es, const char* enText, const char* esText) {
    return es ? esText : enText;
}

inline float lerpF(float a, float b, float t) {
    return a + (b - a) * t;
}

inline Uint8 scaleAlpha(Uint8 baseAlpha, float factor) {
    const float v = std::max(0.0f, std::min(255.0f, static_cast<float>(baseAlpha) * factor));
    return static_cast<Uint8>(v);
}

inline SDL_Color withAlpha(SDL_Color c, float factor) {
    c.a = scaleAlpha(c.a, factor);
    return c;
}

const char* localizedConnStatus(ConnectionStatus st, bool es) {
    switch (st) {
        case ConnectionStatus::Disconnected: return tr(es, "Offline", "Desconectado");
        case ConnectionStatus::Connecting:   return tr(es, "Connecting...", "Conectando...");
        case ConnectionStatus::Connected:    return tr(es, "Online", "En linea");
        case ConnectionStatus::Reconnecting: return tr(es, "Reconnecting...", "Reconectando...");
        case ConnectionStatus::Error:        return tr(es, "Auth Error", "Error Auth");
    }
    return tr(es, "Offline", "Desconectado");
}

const char* localizedVoiceStatus(VoiceStatus st, bool es) {
    switch (st) {
        case VoiceStatus::Disconnected: return tr(es, "Voice Idle", "Voz inactiva");
        case VoiceStatus::Connecting:   return tr(es, "Joining Voice...", "Conectando voz...");
        case VoiceStatus::Handshaking:  return tr(es, "DAVE / UDP...", "Negociando DAVE...");
        case VoiceStatus::Connected:    return tr(es, "Voice Connected", "Voz Conectada");
        case VoiceStatus::Error:        return tr(es, "Voice Error", "Error de voz");
    }
    return tr(es, "Voice Idle", "Voz inactiva");
}

const char* streamQualityDisplayLabel(StreamQualityPreset q, bool es) {
    switch (q) {
        case StreamQualityPreset::Balanced720p60:     return "720p 60fps (4.5 Mbps)";
        case StreamQualityPreset::LowBandwidth720p60: return es ? "720p 60fps Baja (2.5 Mbps)" : "720p 60fps Low (2.5 Mbps)";
        case StreamQualityPreset::Smooth540p60:       return "540p 60fps (2.0 Mbps)";
        case StreamQualityPreset::Pro1080p60:         return "1080p 60fps Pro (6.0 Mbps)";
    }
    return "720p 60fps (4.5 Mbps)";
}

SDL_Color avatarColorForId(const std::string& uid) {
    static constexpr SDL_Color kPalette[8] {
        { 88, 101, 242, 255 },  // Blurple
        { 35, 165, 90, 255 },   // Green
        { 235, 69, 158, 255 },  // Fuchsia
        { 230, 126, 34, 255 },  // Orange
        { 26, 188, 156, 255 },  // Teal
        { 240, 178, 50, 255 },  // Gold
        { 155, 89, 182, 255 },  // Purple
        { 52, 152, 219, 255 }   // Sky Blue
    };
    size_t h = 0;
    for (unsigned char c : uid) {
        h = h * 33u + c;
    }
    return kPalette[h % 8];
}

std::string guildInitials(const std::string& name) {
    std::string out;
    bool nextWord = true;
    for (unsigned char c : name) {
        if (std::isspace(c) || c == '-' || c == '_' || c == '/') {
            nextWord = true;
            continue;
        }
        if (nextWord && std::isalnum(c)) {
            out.push_back(static_cast<char>(std::toupper(c)));
            nextWord = false;
            if (out.size() == 2) {
                break;
            }
        }
    }
    if (out.empty()) {
        for (unsigned char c : name) {
            if (std::isalnum(c)) {
                out.push_back(static_cast<char>(std::toupper(c)));
                if (out.size() == 2) break;
            }
        }
    }
    return out.empty() ? std::string("S") : out;
}

std::string cleanDiscordTextForFont(const std::string& raw,
                                      const std::vector<Channel>* channels = nullptr) {
    std::string expanded;
    expanded.reserve(raw.size());
    for (size_t i = 0; i < raw.size();) {
        if (raw[i] == '<' && i + 3 < raw.size()) {
            const size_t close = raw.find('>', i + 1);
            if (close != std::string::npos && (close - i) <= 64) {
                const std::string inner = raw.substr(i + 1, close - i - 1);
                if (inner.rfind(":", 0) == 0 || inner.rfind("a:", 0) == 0) {
                    const size_t p1 = inner.find(':');
                    const size_t p2 = (p1 != std::string::npos) ? inner.find(':', p1 + 1) : std::string::npos;
                    if (p2 != std::string::npos && p2 > p1 + 1) {
                        expanded += ":" + inner.substr(p1 + 1, p2 - p1 - 1) + ":";
                        i = close + 1;
                        continue;
                    }
                } else if (inner.size() > 1 && inner[0] == '#') {
                    const std::string cid = inner.substr(1);
                    std::string resolved = "#channel";
                    if (channels) {
                        for (const auto& ch : *channels) {
                            if (ch.id == cid && !ch.name.empty()) {
                                resolved = "#" + ch.name;
                                break;
                            }
                        }
                    }
                    expanded += resolved;
                    i = close + 1;
                    continue;
                }
            }
        }
        expanded.push_back(raw[i++]);
    }

    std::string out;
    out.reserve(expanded.size());
    for (size_t i = 0; i < expanded.size();) {
        const uint8_t c = static_cast<uint8_t>(expanded[i]);
        if (c < 0x80u) {
            out.push_back(static_cast<char>(c));
            ++i;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < expanded.size()) {
            out.push_back(expanded[i]);
            out.push_back(expanded[i + 1]);
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < expanded.size()) {
            const uint32_t cp = ((static_cast<uint32_t>(c) & 0x0Fu) << 12) |
                                ((static_cast<uint32_t>(static_cast<uint8_t>(expanded[i + 1])) & 0x3Fu) << 6) |
                                (static_cast<uint32_t>(static_cast<uint8_t>(expanded[i + 2])) & 0x3Fu);
            if (cp == 0x200Du || (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
                (cp >= 0x2600u && cp <= 0x27BFu)) {
                i += 3;
            } else {
                out.push_back(expanded[i]);
                out.push_back(expanded[i + 1]);
                out.push_back(expanded[i + 2]);
                i += 3;
            }
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < expanded.size()) {
            i += 4;
        } else {
            ++i;
        }
    }
    return out;
}

std::string formatShortTime(const std::string& isoTs) {
    const size_t tPos = isoTs.find('T');
    if (tPos != std::string::npos && tPos + 6 <= isoTs.size()) {
        return isoTs.substr(tPos + 1, 5);
    }
    return {};
}

std::string trimCopy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string truncateLabel(const std::string& s, size_t maxChars) {
    if (s.size() <= maxChars || maxChars < 4) return s;
    return s.substr(0, maxChars - 1) + ".";
}

}  // namespace

AppUi::~AppUi() {
    shutdown();
}

bool AppUi::init(const std::string& fontPath, const std::string& logoBmpPath) {
    PSC_LOG_INFO("UI", "Calling SDL_Init(SDL_INIT_VIDEO)...");
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        PSC_LOG_ERROR("UI", std::string("SDL_Init failed: ") + SDL_GetError());
        return false;
    }

    PSC_LOG_INFO("UI", "Calling TTF_Init()...");
    if (TTF_Init() < 0) {
        PSC_LOG_ERROR("UI", std::string("TTF_Init failed: ") + TTF_GetError());
        return false;
    }

    PSC_LOG_INFO("UI", "Creating 1920x1080 SDL_Window...");
    window_ = SDL_CreateWindow("PSCordia", 0, 0, kWidth, kHeight, 0);
    if (!window_) {
        PSC_LOG_ERROR("UI", std::string("SDL_CreateWindow failed: ") + SDL_GetError());
        return false;
    }

    PSC_LOG_INFO("UI", "Creating SDL_Renderer...");
    renderer_ = SDL_CreateRenderer(window_, 0, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) {
        PSC_LOG_WARN("UI", std::string("Primary SDL_CreateRenderer failed: ") + SDL_GetError());
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
    }
    if (!renderer_) {
        PSC_LOG_WARN("UI", std::string("Fallback accelerated renderer failed: ") + SDL_GetError());
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) {
        PSC_LOG_ERROR("UI", std::string("SDL_CreateRenderer failed: ") + SDL_GetError());
        return false;
    }

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    fontSmall_ = TTF_OpenFont(fontPath.c_str(), 15);
    fontRegular_ = TTF_OpenFont(fontPath.c_str(), 19);
    fontTitle_ = TTF_OpenFont(fontPath.c_str(), 26);
    if (!fontRegular_) {
        PSC_LOG_WARN("UI", "Failed to load font: " + fontPath);
    }

    SDL_Surface* bmp = SDL_LoadBMP(logoBmpPath.c_str());
    if (bmp) {
        logoTex_ = SDL_CreateTextureFromSurface(renderer_, bmp);
        SDL_FreeSurface(bmp);
    } else {
        PSC_LOG_WARN("UI", "Could not load logo.bmp: " + logoBmpPath);
    }

    createCircleTexture();

    PSC_LOG_INFO("UI", "SDL2 1080p Discord UI ready");
    return true;
}

void AppUi::shutdown() {
    clearTextCache();
    if (circleTex_) {
        SDL_DestroyTexture(circleTex_);
        circleTex_ = nullptr;
    }
    if (videoTex_) {
        SDL_DestroyTexture(videoTex_);
        videoTex_ = nullptr;
        videoTexW_ = 0;
        videoTexH_ = 0;
    }
    if (logoTex_) {
        SDL_DestroyTexture(logoTex_);
        logoTex_ = nullptr;
    }
    if (fontSmall_) {
        TTF_CloseFont(fontSmall_);
        fontSmall_ = nullptr;
    }
    if (fontRegular_) {
        TTF_CloseFont(fontRegular_);
        fontRegular_ = nullptr;
    }
    if (fontTitle_) {
        TTF_CloseFont(fontTitle_);
        fontTitle_ = nullptr;
    }
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    TTF_Quit();
    SDL_Quit();
}

bool AppUi::saveScreenshotBmp(const std::string& path) const {
    if (!renderer_) return false;
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, kWidth, kHeight, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) return false;
    const int rc = SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch);
    bool ok = false;
    if (rc == 0) {
        ok = (SDL_SaveBMP(surf, path.c_str()) == 0);
    }
    SDL_FreeSurface(surf);
    return ok;
}

void AppUi::createCircleTexture() {
    if (!renderer_) return;
    constexpr int kSize = 128;
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, kSize, kSize, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) return;

    SDL_LockSurface(surf);
    const double center = (kSize - 1) * 0.5;
    const double radius = 62.0;
    for (int y = 0; y < kSize; ++y) {
        auto* row = reinterpret_cast<Uint32*>(static_cast<Uint8*>(surf->pixels) + y * surf->pitch);
        const double dy = static_cast<double>(y) - center;
        for (int x = 0; x < kSize; ++x) {
            const double dx = static_cast<double>(x) - center;
            const double dist = std::sqrt(dx * dx + dy * dy);
            const double edge = std::max(0.0, std::min(1.0, (radius + 0.5) - dist));
            const Uint8 a = static_cast<Uint8>(edge * 255.0);
            row[x] = (static_cast<Uint32>(a) << 24) | 0x00FFFFFFu;
        }
    }
    SDL_UnlockSurface(surf);

    circleTex_ = SDL_CreateTextureFromSurface(renderer_, surf);
    if (circleTex_) {
        SDL_SetTextureBlendMode(circleTex_, SDL_BLENDMODE_BLEND);
    }
    SDL_FreeSurface(surf);
}

void AppUi::clearTextCache() {
    for (auto& kv : textCache_) {
        if (kv.second.tex) {
            SDL_DestroyTexture(kv.second.tex);
        }
    }
    textCache_.clear();
}

const AppUi::CachedTextEntry* AppUi::getOrCreateText(const std::string& text,
                                                     TTF_Font* font,
                                                     SDL_Color color,
                                                     int maxW) {
    if (!renderer_ || !font || text.empty()) {
        return nullptr;
    }

    const char fontTag = (font == fontSmall_) ? 'S' : ((font == fontTitle_) ? 'T' : 'R');
    std::string key;
    key.reserve(text.size() + 24);
    key.push_back(fontTag);
    key.push_back('|');
    key += std::to_string(maxW);
    key.push_back('|');
    key += std::to_string(color.r);
    key.push_back(',');
    key += std::to_string(color.g);
    key.push_back(',');
    key += std::to_string(color.b);
    key.push_back('|');
    key += text;

    auto it = textCache_.find(key);
    if (it != textCache_.end()) {
        it->second.lastFrame = renderFrameIdx_;
        return &it->second;
    }

    if (textCache_.size() >= 256) {
        auto oldest = textCache_.begin();
        for (auto cit = textCache_.begin(); cit != textCache_.end(); ++cit) {
            if (cit->second.lastFrame < oldest->second.lastFrame) {
                oldest = cit;
            }
        }
        if (oldest->second.tex) {
            SDL_DestroyTexture(oldest->second.tex);
        }
        textCache_.erase(oldest);
    }

    const SDL_Color opaque { color.r, color.g, color.b, 255 };
    SDL_Surface* surf = (maxW > 0)
        ? TTF_RenderUTF8_Blended_Wrapped(font, text.c_str(), opaque, static_cast<Uint32>(maxW))
        : TTF_RenderUTF8_Blended(font, text.c_str(), opaque);
    if (!surf) {
        return nullptr;
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, surf);
    const int sw = surf->w;
    const int sh = surf->h;
    SDL_FreeSurface(surf);
    if (!tex) {
        return nullptr;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    auto inserted = textCache_.emplace(std::move(key), CachedTextEntry{tex, sw, sh, renderFrameIdx_});
    return &inserted.first->second;
}

void AppUi::drawRect(int x, int y, int w, int h, SDL_Color color) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_Rect r { x, y, w, h };
    SDL_RenderFillRect(renderer_, &r);
}

void AppUi::drawRoundedRect(int x, int y, int w, int h, int radius, SDL_Color color) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    const int r = std::max(0, std::min(radius, std::min(w, h) / 2));
    if (r <= 1) {
        drawRect(x, y, w, h, color);
        return;
    }

    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_Rect rects[128];
    int count = 0;
    auto flush = [&]() {
        if (count > 0) {
            SDL_RenderFillRects(renderer_, rects, count);
            count = 0;
        }
    };

    if (h > 2 * r) {
        rects[count++] = SDL_Rect{ x, y + r, w, h - 2 * r };
    }
    const int r2 = r * r;
    for (int dy = 0; dy < r; ++dy) {
        const int distY = r - dy;
        const int dx = static_cast<int>(std::sqrt(static_cast<double>(r2 - distY * distY)) + 0.5);
        const int inset = r - dx;
        const int lineW = w - 2 * inset;
        if (lineW > 0) {
            if (count + 2 > 128) flush();
            rects[count++] = SDL_Rect{ x + inset, y + dy, lineW, 1 };
            rects[count++] = SDL_Rect{ x + inset, y + h - 1 - dy, lineW, 1 };
        }
    }
    flush();
}

void AppUi::drawRoundedOutline(int x, int y, int w, int h, int radius, SDL_Color color) {
    if (!renderer_ || w <= 1 || h <= 1) return;
    const int r = std::max(0, std::min(radius, std::min(w, h) / 2));
    if (r <= 1) {
        drawOutline(x, y, w, h, color);
        return;
    }
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);

    constexpr int kArcSteps = 6;
    SDL_Point pts[41];
    int n = 0;
    const double baseAngles[4] = { 3.141592653589793, 4.71238898038469, 0.0, 1.5707963267948966 };
    const int cxs[4] = { x + r, x + w - 1 - r, x + w - 1 - r, x + r };
    const int cys[4] = { y + r, y + r, y + h - 1 - r, y + h - 1 - r };

    for (int c = 0; c < 4; ++c) {
        for (int i = 0; i <= kArcSteps; ++i) {
            const double ang = baseAngles[c] + (1.5707963267948966 * static_cast<double>(i)) / static_cast<double>(kArcSteps);
            pts[n].x = cxs[c] + static_cast<int>(std::round(std::cos(ang) * r));
            pts[n].y = cys[c] + static_cast<int>(std::round(std::sin(ang) * r));
            ++n;
        }
    }
    pts[n++] = pts[0];
    SDL_RenderDrawLines(renderer_, pts, n);
}

void AppUi::drawOutline(int x, int y, int w, int h, SDL_Color color) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_Rect r { x, y, w, h };
    SDL_RenderDrawRect(renderer_, &r);
}

void AppUi::drawThickOutline(int x, int y, int w, int h, int thickness, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    for (int i = 0; i < thickness; ++i) {
        SDL_Rect r { x + i, y + i, std::max(1, w - 2 * i), std::max(1, h - 2 * i) };
        SDL_RenderDrawRect(renderer_, &r);
    }
}

void AppUi::drawFilledCircle(int cx, int cy, int radius, SDL_Color color) {
    if (!renderer_ || radius <= 0) return;
    if (circleTex_) {
        SDL_SetTextureColorMod(circleTex_, color.r, color.g, color.b);
        SDL_SetTextureAlphaMod(circleTex_, color.a);
        SDL_Rect dst { cx - radius, cy - radius, radius * 2, radius * 2 };
        SDL_RenderCopy(renderer_, circleTex_, nullptr, &dst);
        return;
    }
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_Rect rects[128];
    int count = 0;
    const int r2 = radius * radius;
    for (int dy = -radius; dy <= radius; ++dy) {
        const int span = static_cast<int>(std::sqrt(static_cast<double>(r2 - dy * dy)) + 0.5);
        if (count >= 128) {
            SDL_RenderFillRects(renderer_, rects, count);
            count = 0;
        }
        rects[count++] = SDL_Rect{ cx - span, cy + dy, span * 2 + 1, 1 };
    }
    if (count > 0) {
        SDL_RenderFillRects(renderer_, rects, count);
    }
}

void AppUi::drawCircleOutline(int cx, int cy, int radius, SDL_Color color) {
    if (!renderer_ || radius <= 0) return;
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    constexpr int kSegs = 28;
    SDL_Point pts[kSegs + 1];
    for (int i = 0; i < kSegs; ++i) {
        const double ang = (6.283185307179586 * static_cast<double>(i)) / static_cast<double>(kSegs);
        pts[i].x = cx + static_cast<int>(std::round(std::cos(ang) * radius));
        pts[i].y = cy + static_cast<int>(std::round(std::sin(ang) * radius));
    }
    pts[kSegs] = pts[0];
    SDL_RenderDrawLines(renderer_, pts, kSegs + 1);
}

void AppUi::drawSpeakerIcon(int x, int y, SDL_Color color) {
    if (!renderer_) return;
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    // Speaker body (18x18 icon space centered near x,y)
    SDL_Rect body { x + 1, y + 6, 4, 6 };
    SDL_RenderFillRect(renderer_, &body);
    // Speaker cone trapezoid
    for (int dx = 0; dx < 5; ++dx) {
        SDL_RenderDrawLine(renderer_, x + 5 + dx, y + 6 - dx, x + 5 + dx, y + 11 + dx);
    }
    // Two crisp sound wave arcs
    SDL_RenderDrawLine(renderer_, x + 12, y + 6, x + 13, y + 8);
    SDL_RenderDrawLine(renderer_, x + 13, y + 8, x + 13, y + 10);
    SDL_RenderDrawLine(renderer_, x + 13, y + 10, x + 12, y + 12);

    SDL_RenderDrawLine(renderer_, x + 15, y + 4, x + 16, y + 7);
    SDL_RenderDrawLine(renderer_, x + 16, y + 7, x + 16, y + 11);
    SDL_RenderDrawLine(renderer_, x + 16, y + 11, x + 15, y + 14);
}

void AppUi::drawHashIcon(int x, int y, SDL_Color color) {
    if (!renderer_) return;
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    // Crisp slanted # vector icon (18x18 space)
    SDL_Rect h1 { x + 2, y + 5, 13, 2 };
    SDL_Rect h2 { x + 1, y + 11, 13, 2 };
    SDL_RenderFillRect(renderer_, &h1);
    SDL_RenderFillRect(renderer_, &h2);
    SDL_RenderDrawLine(renderer_, x + 6, y + 2, x + 4, y + 15);
    SDL_RenderDrawLine(renderer_, x + 7, y + 2, x + 5, y + 15);
    SDL_RenderDrawLine(renderer_, x + 12, y + 2, x + 10, y + 15);
    SDL_RenderDrawLine(renderer_, x + 13, y + 2, x + 11, y + 15);
}

void AppUi::drawMicIcon(int x, int y, bool muted, SDL_Color color) {
    if (!renderer_) return;
    // Capsule (18x18 space)
    drawRoundedRect(x + 6, y + 1, 6, 10, 3, color);
    // Cradle U-arc
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_RenderDrawLine(renderer_, x + 3, y + 7, x + 3, y + 10);
    SDL_RenderDrawLine(renderer_, x + 14, y + 7, x + 14, y + 10);
    SDL_RenderDrawLine(renderer_, x + 4, y + 11, x + 5, y + 12);
    SDL_RenderDrawLine(renderer_, x + 13, y + 11, x + 12, y + 12);
    SDL_RenderDrawLine(renderer_, x + 5, y + 13, x + 12, y + 13);
    // Stem + base
    SDL_Rect stem { x + 8, y + 13, 2, 3 };
    SDL_Rect base { x + 5, y + 16, 8, 2 };
    SDL_RenderFillRect(renderer_, &stem);
    SDL_RenderFillRect(renderer_, &base);

    if (muted) {
        SDL_SetRenderDrawColor(renderer_, kColRed.r, kColRed.g, kColRed.b, 255);
        SDL_RenderDrawLine(renderer_, x + 2, y + 15, x + 16, y + 2);
        SDL_RenderDrawLine(renderer_, x + 3, y + 15, x + 16, y + 3);
        SDL_RenderDrawLine(renderer_, x + 2, y + 14, x + 15, y + 2);
    }
}

void AppUi::drawGearIcon(int x, int y, SDL_Color color) {
    if (!renderer_) return;
    const int cx = x + 9;
    const int cy = y + 9;
    // Outer ring
    drawFilledCircle(cx, cy, 5, color);
    // 8 teeth
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    const int offs[8][2] = {
        {0, -7}, {0, 7}, {-7, 0}, {7, 0},
        {-5, -5}, {5, -5}, {-5, 5}, {5, 5}
    };
    for (int i = 0; i < 8; ++i) {
        SDL_Rect t { cx + offs[i][0] - 1, cy + offs[i][1] - 1, 3, 3 };
        SDL_RenderFillRect(renderer_, &t);
    }
    // Inner cutout (matches sidebar/userBar dark color)
    drawFilledCircle(cx, cy, 2, SDL_Color{ 35, 36, 40, 255 });
}

void AppUi::drawBadge(int x, int y, int w, int h, SDL_Color bg, SDL_Color border,
                      const std::string& label, SDL_Color fg) {
    drawRoundedRect(x, y, w, h, h / 2, bg);
    drawRoundedOutline(x, y, w, h, h / 2, border);
    const int tw = measureTextWidth(label, fontSmall_);
    const int tx = x + std::max(5, (w - tw) / 2);
    // Keep badges crisp and single-line (never wrap "LIVE" -> "LIV/E" or "PS4" -> "PS/4")
    drawText(label, tx, y + (h - 18) / 2, fg, fontSmall_, 0);
}

int AppUi::measureTextWidth(const std::string& text, TTF_Font* font) {
    if (!font || text.empty()) return 0;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(font, text.c_str(), &w, &h) == 0) {
        return w;
    }
    return static_cast<int>(text.size()) * 10;
}

void AppUi::drawText(const std::string& text, int x, int y, SDL_Color color, TTF_Font* font, int maxW) {
    const CachedTextEntry* entry = getOrCreateText(text, font, color, maxW);
    if (!entry || !entry->tex) return;
    SDL_SetTextureAlphaMod(entry->tex, color.a);
    SDL_Rect dst { x, y, entry->w, entry->h };
    SDL_RenderCopy(renderer_, entry->tex, nullptr, &dst);
}

void AppUi::updateVideoFrame(const Yuv420Frame& frame) {
    if (!renderer_ || frame.width == 0 || frame.height == 0) return;
    const int w = static_cast<int>(frame.width);
    const int h = static_cast<int>(frame.height);
    if (!videoTex_ || videoTexW_ != w || videoTexH_ != h) {
        if (videoTex_) {
            SDL_DestroyTexture(videoTex_);
            videoTex_ = nullptr;
        }
        videoTex_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, w, h);
        videoTexW_ = w;
        videoTexH_ = h;
    }
    if (videoTex_) {
        SDL_UpdateYUVTexture(videoTex_, nullptr,
                             frame.y.data(), w,
                             frame.u.data(), w / 2,
                             frame.v.data(), w / 2);
    }
}

void AppUi::renderMembersPanel(const UiViewState& state,
                               const AvatarCache* avatars,
                               int panelX, int panelW, int topY, int bottomY) {
    const UiPalette pal = paletteForTheme(state.uiTheme);
    const auto& snap = state.snapshot;
    const bool es = state.uiSpanish;

    drawRect(panelX, topY, panelW, bottomY - topY, pal.membersBg);
    drawRect(panelX, topY, 1, bottomY - topY, pal.hairline);

    int y = topY + 20;

    // Section 1: Users currently in Voice Channel
    if (!snap.speakers.empty()) {
        const std::string hdr = std::string(tr(es, "IN VOICE  —  ", "EN VOZ  —  ")) +
                                std::to_string(snap.speakers.size());
        drawText(hdr, panelX + 18, y, kColSubtle, fontSmall_);
        y += 28;

        for (size_t i = 0; i < snap.speakers.size() && y + 44 < bottomY - 120; ++i) {
            const auto& sp = snap.speakers[i];
            if (sp.speaking) {
                drawRoundedRect(panelX + 10, y - 3, panelW - 20, 42, 8, pal.hover);
            }
            const int avX = panelX + 34;
            const int avY = y + 18;
            if (sp.speaking) {
                drawFilledCircle(avX, avY, 18, kColGreen);
            }
            SDL_Texture* avTex = avatars ? avatars->get(sp.userId) : nullptr;
            if (avTex) {
                SDL_Rect dst { avX - 15, avY - 15, 30, 30 };
                SDL_RenderCopy(renderer_, avTex, nullptr, &dst);
            } else {
                drawFilledCircle(avX, avY, 15, avatarColorForId(sp.userId));
                std::string ini = sp.displayName.empty() ? "?" : sp.displayName.substr(0, 1);
                ini[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(ini[0])));
                drawText(ini, avX - 5, avY - 9, kColText, fontSmall_);
            }
            drawFilledCircle(avX + 12, avY + 12, 6, pal.membersBg);
            drawFilledCircle(avX + 12, avY + 12, 4, (sp.selfMute || sp.localMuted) ? kColRed : kColGreen);

            const std::string nm = truncateLabel(
                sp.displayName.empty() ? std::string(tr(es, "Participant", "Participante")) : sp.displayName, 14);
            drawText(nm, panelX + 60, y + 4, sp.speaking ? kColText : kColBody, fontSmall_, panelW - 118);
            if (sp.selfStream) {
                drawBadge(panelX + panelW - 64, y + 7, 52, 20, kColRed, kColRed, "LIVE", kColText);
            } else if (sp.selfMute || sp.localMuted) {
                drawMicIcon(panelX + panelW - 34, y + 9, true, kColSubtle);
            } else if (sp.speaking) {
                drawSpeakerIcon(panelX + panelW - 34, y + 9, kColGreen);
            }
            y += 46;
        }
        y += 14;
    }

    // Section 2: Online members (self + unique message authors)
    struct MemberRow {
        std::string id;
        std::string name;
        std::string sub;
    };
    std::vector<MemberRow> online;
    std::unordered_set<std::string> seen;

    if (!snap.selfUser.id.empty()) {
        seen.insert(snap.selfUser.id);
        const std::string selfName = snap.selfUser.globalName.empty()
            ? snap.selfUser.username : snap.selfUser.globalName;
        online.push_back({ snap.selfUser.id, selfName.empty() ? "You" : selfName,
                           tr(es, "Playing on PS4", "Jugando en PS4") });
    }
    for (const auto& msg : snap.messages) {
        if (msg.authorId.empty() || seen.count(msg.authorId)) continue;
        seen.insert(msg.authorId);
        std::string nm = cleanDiscordTextForFont(msg.authorName);
        if (nm.empty()) nm = msg.authorName;
        online.push_back({ msg.authorId, nm, "" });
        if (online.size() >= 10) break;
    }

    if (!online.empty() && y + 40 < bottomY) {
        const std::string hdr = std::string(tr(es, "ONLINE  —  ", "EN LINEA  —  ")) +
                                std::to_string(online.size());
        drawText(hdr, panelX + 18, y, kColSubtle, fontSmall_);
        y += 28;

        for (const auto& m : online) {
            if (y + 44 > bottomY - 10) break;
            const int avX = panelX + 34;
            const int avY = y + 18;
            SDL_Texture* avTex = avatars ? avatars->get(m.id) : nullptr;
            if (avTex) {
                SDL_Rect dst { avX - 15, avY - 15, 30, 30 };
                SDL_RenderCopy(renderer_, avTex, nullptr, &dst);
            } else {
                drawFilledCircle(avX, avY, 15, avatarColorForId(m.id));
                std::string ini = m.name.empty() ? "?" : m.name.substr(0, 1);
                ini[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(ini[0])));
                drawText(ini, avX - 5, avY - 9, kColText, fontSmall_);
            }
            drawFilledCircle(avX + 12, avY + 12, 6, pal.membersBg);
            drawFilledCircle(avX + 12, avY + 12, 4, kColGreen);

            if (!m.sub.empty()) {
                drawText(truncateLabel(m.name, 16), panelX + 60, y + 1, kColText, fontSmall_, panelW - 72);
                drawText(m.sub, panelX + 60, y + 20, kColSubtle, fontSmall_, panelW - 72);
                y += 48;
            } else {
                drawText(truncateLabel(m.name, 16), panelX + 60, y + 8, kColMuted, fontSmall_, panelW - 72);
                y += 44;
            }
        }
    }
}

void AppUi::renderSpotlight(const UiViewState& state) {
    const UiPalette pal = paletteForTheme(state.uiTheme);
    const auto& snap = state.snapshot;
    const bool es = state.uiSpanish;

    SDL_SetRenderDrawColor(renderer_, 8, 9, 12, 255);
    SDL_RenderClear(renderer_);

    if (state.watchingVideo && videoTex_ && videoTexW_ > 0 && videoTexH_ > 0) {
        const float scale = std::min(static_cast<float>(kWidth) / static_cast<float>(videoTexW_),
                                     static_cast<float>(kHeight) / static_cast<float>(videoTexH_));
        const int dstW = static_cast<int>(static_cast<float>(videoTexW_) * scale);
        const int dstH = static_cast<int>(static_cast<float>(videoTexH_) * scale);
        SDL_Rect dst { (kWidth - dstW) / 2, (kHeight - dstH) / 2, dstW, dstH };
        SDL_RenderCopy(renderer_, videoTex_, nullptr, &dst);
    } else {
        drawRoundedRect(540, 410, 840, 220, 18, pal.modalBg);
        drawRoundedOutline(540, 410, 840, 220, 18, pal.accent);
        drawText(tr(es, "Connecting to Discord Go Live Stream...", "Conectando al Stream Go Live de Discord..."),
                 610, 468, kColText, fontTitle_);
        const std::string sub = snap.activeStreamLabel.empty()
            ? tr(es, "Waiting for H.264 keyframes over UDP/DAVE...", "Esperando keyframes H.264 sobre UDP/DAVE...")
            : (std::string(tr(es, "Stream: @", "Stream: @")) + snap.activeStreamLabel);
        drawText(sub, 610, 524, kColMuted, fontRegular_);
    }

    drawRect(0, 0, kWidth, 56, SDL_Color{10, 12, 16, 185});
    drawBadge(24, 12, 92, 32, kColRed, kColRed, "LIVE", kColText);
    const std::string who = snap.activeStreamLabel.empty() ? "Stream" : ("@" + snap.activeStreamLabel);
    drawText(who + (state.watchingVideo
                        ? ("  (" + std::to_string(state.videoW) + "x" + std::to_string(state.videoH) + ")")
                        : ""),
             132, 16, kColText, fontRegular_);

    drawBadge(kWidth - 260, 12, 236, 32,
              snap.micMuted ? kColRedSoft : kColGreenSoft,
              snap.micMuted ? kColRed : kColGreen,
              snap.micMuted ? tr(es, "MIC: MUTED [Sq]", "MICRO: MUTEADO [Cuad]")
                            : tr(es, "MIC: LIVE [Sq]", "MICRO: ACTIVO [Cuad]"),
              snap.micMuted ? kColRed : kColGreen);

    drawRect(0, kHeight - 46, kWidth, 46, SDL_Color{10, 12, 16, 185});
    drawText(tr(es, "[Circle] Back to Stage Grid   |   [Square] Mute Mic   |   [Triangle] Stop Watching",
                "[Circulo] Volver al Stage Grid   |   [Cuadrado] Mutear Micro   |   [Triangulo] Dejar de ver"),
             30, kHeight - 33, kColMuted, fontSmall_);

    SDL_RenderPresent(renderer_);
}

void AppUi::renderVoiceStageGrid(const UiViewState& state, const AvatarCache* avatars) {
    const UiPalette pal = paletteForTheme(state.uiTheme);
    const auto& snap = state.snapshot;
    const bool es = state.uiSpanish;

    SDL_SetRenderDrawColor(renderer_, pal.stageBg.r, pal.stageBg.g, pal.stageBg.b, 255);
    SDL_RenderClear(renderer_);

    // Header bar
    drawRect(0, 0, kWidth, 74, pal.rail);
    drawRect(0, 73, kWidth, 1, pal.hairline);
    if (logoTex_) {
        SDL_Rect logoDst { 24, 15, 44, 44 };
        SDL_RenderCopy(renderer_, logoTex_, nullptr, &logoDst);
    }
    drawSpeakerIcon(86, 28, kColGreen);
    const std::string title = snap.voiceChannelName.empty()
        ? tr(es, "Voice Channel", "Canal de Voz")
        : snap.voiceChannelName;
    drawText(title, 114, 20, kColText, fontTitle_, 490);

    drawBadge(624, 21, 174, 32,
              snap.daveActive ? kColGreenSoft : kColYellowSoft,
              snap.daveActive ? kColGreen : kColYellow,
              snap.daveActive ? "DAVE E2EE: ON" : "DAVE: READY",
              snap.daveActive ? kColGreen : kColYellow);
    drawBadge(814, 21, 202, 32,
              state.daemonIsExternal ? kColGreenSoft : pal.accentSoft,
              state.daemonIsExternal ? kColGreen : pal.accent,
              state.daemonIsExternal ? tr(es, "Background Daemon", "Daemon 2do Plano")
                                     : tr(es, "Embedded Mode", "Modo Embebido"),
              state.daemonIsExternal ? kColGreen : pal.accentText);

    if (snap.streamStatus == StreamStatus::Broadcasting) {
        drawBadge(1026, 21, 142, 32, kColRedSoft, kColRed,
                  tr(es, "LIVE [R2]", "VIVO [R2]"), kColRed);
    } else if (snap.streamStatus == StreamStatus::Connecting && !state.watchingStreamRequested) {
        drawBadge(1026, 21, 142, 32, kColYellowSoft, kColYellow,
                  tr(es, "GO LIVE...", "INICIANDO..."), kColYellow);
    } else if (snap.streamStatus == StreamStatus::Error) {
        drawBadge(1026, 21, 142, 32, kColRedSoft, kColRed,
                  tr(es, "LIVE ERR", "ERR VIVO"), kColRed);
    }

    // Smoothed TX/RX live audio meters
    drawText("TX", 1180, 27, kColMuted, fontSmall_);
    drawRoundedRect(1214, 31, 130, 12, 6, pal.card);
    const int txW = static_cast<int>(std::min(1.0f, smoothMicRms_ * 5.0f) * 130.0f);
    if (txW > 0 && !snap.micMuted) {
        drawRoundedRect(1214, 31, std::max(10, txW), 12, 6, kColGreen);
    }

    drawText("RX", 1370, 27, kColMuted, fontSmall_);
    drawRoundedRect(1404, 31, 130, 12, 6, pal.card);
    const int rxW = static_cast<int>(std::min(1.0f, smoothRxRms_ * 4.5f) * 130.0f);
    if (rxW > 0) {
        drawRoundedRect(1404, 31, std::max(10, rxW), 12, 6, pal.accent);
    }

    drawBadge(1564, 21, 166, 32, pal.hover, pal.divider,
              tr(es, "[L2] Chat View", "[L2] Vista Chat"), kColText);
    drawBadge(1744, 21, 150, 32, pal.hover, pal.divider,
              tr(es, "[L3] Settings", "[L3] Ajustes"), kColText);

    // 3x2 Participant Cards with rounded corners & pulsing speaking glow
    const int totalPeers = static_cast<int>(snap.speakers.size());
    constexpr int kCols = 3;
    constexpr int kPerPage = 6;
    const int page = (totalPeers > 0) ? (std::max(0, state.selectedParticipantIdx) / kPerPage) : 0;
    const int startIdx = page * kPerPage;

    constexpr int kPadX = 48;
    constexpr int kGap = 24;
    constexpr int kCardW = (kWidth - kPadX * 2 - kGap * (kCols - 1)) / kCols;
    constexpr int kCardH = 382;
    constexpr int kGridTop = 108;

    if (totalPeers == 0) {
        drawRoundedRect(540, 380, 840, 220, 18, pal.stageCard);
        drawRoundedOutline(540, 380, 840, 220, 18, pal.divider);
        drawText(tr(es, "Connected to Voice Channel", "Conectado al Canal de Voz"),
                 660, 446, kColText, fontTitle_);
        drawText(tr(es, "Waiting for participants... Press [L2] to return to Chat.",
                    "Esperando participantes... Pulsa [L2] para volver al Chat."),
                 610, 504, kColMuted, fontRegular_);
    } else {
        for (int slot = 0; slot < kPerPage && (startIdx + slot) < totalPeers; ++slot) {
            const int idx = startIdx + slot;
            const auto& sp = snap.speakers[static_cast<size_t>(idx)];
            const int col = slot % kCols;
            const int row = slot / kCols;
            const int cx = kPadX + col * (kCardW + kGap);
            const int cy = kGridTop + row * (kCardH + kGap);
            const bool isSel = (idx == state.selectedParticipantIdx);
            const bool isSelf = (!snap.selfUser.id.empty() && sp.userId == snap.selfUser.id);

            drawRoundedRect(cx, cy, kCardW, kCardH, 18, isSel ? pal.sidebar : pal.stageCard);
            if (isSel) {
                // Sleek top accent highlight bar inside selected participant card
                drawRoundedRect(cx + 42, cy + 4, kCardW - 84, 4, 2, pal.accent);
            }
            if (sp.speaking) {
                drawRoundedOutline(cx, cy, kCardW, kCardH, 18, kColGreen);
                drawRoundedOutline(cx + 1, cy + 1, kCardW - 2, kCardH - 2, 17, kColGreen);
            } else if (isSel) {
                drawRoundedOutline(cx, cy, kCardW, kCardH, 18, pal.accent);
                drawRoundedOutline(cx + 1, cy + 1, kCardW - 2, kCardH - 2, 17, pal.accent);
            } else {
                drawRoundedOutline(cx, cy, kCardW, kCardH, 18, pal.divider);
            }

            // Circular Avatar with animated speaking ring
            const int avCenterX = cx + kCardW / 2;
            const int avCenterY = cy + 136;
            constexpr int kAvRadius = 64;
            if (sp.speaking) {
                const float pulse = 0.5f + 0.5f * std::sin(animTime_ * 7.5f);
                const int pulseR = kAvRadius + 9 + static_cast<int>(pulse * 8.0f);
                drawFilledCircle(avCenterX, avCenterY, pulseR,
                                 SDL_Color{35, 165, 90, static_cast<Uint8>(55 + pulse * 60)});
                drawFilledCircle(avCenterX, avCenterY, kAvRadius + 5, kColGreen);
            } else if (isSel) {
                drawFilledCircle(avCenterX, avCenterY, kAvRadius + 4, pal.accent);
            }

            SDL_Texture* avTex = avatars ? avatars->get(sp.userId) : nullptr;
            if (avTex) {
                SDL_Rect avDst { avCenterX - kAvRadius, avCenterY - kAvRadius, kAvRadius * 2, kAvRadius * 2 };
                SDL_RenderCopy(renderer_, avTex, nullptr, &avDst);
            } else {
                drawFilledCircle(avCenterX, avCenterY, kAvRadius, avatarColorForId(sp.userId));
                std::string initial = sp.displayName.empty() ? "?" : sp.displayName.substr(0, 1);
                initial[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(initial[0])));
                const int iw = measureTextWidth(initial, fontTitle_);
                drawText(initial, avCenterX - iw / 2, avCenterY - 16, kColText, fontTitle_);
            }

            // LIVE / YOU badges
            if (sp.selfStream) {
                drawBadge(cx + kCardW - 122, cy + 18, 102, 28, kColRed, kColRed, "LIVE [X]", kColText);
            }
            if (isSelf) {
                drawBadge(cx + 18, cy + 18, 78, 28, pal.accentSoft, pal.accent, tr(es, "YOU", "TU"), pal.accentText);
            }

            // Display Name (never expose raw Discord userId while profile resolves — GRID-01)
            const std::string rawName = sp.displayName.empty()
                ? std::string(tr(es, "Participant", "Participante"))
                : sp.displayName;
            std::string nameStr = truncateLabel(rawName, 24);
            const int nameW = measureTextWidth(nameStr, fontRegular_);
            drawText(nameStr, cx + std::max(20, (kCardW - nameW) / 2), cy + 224, kColText, fontRegular_, kCardW - 40);

            if (sp.localMuted || sp.selfMute) {
                drawBadge(cx + (kCardW - 156) / 2, cy + 262, 156, 30,
                          kColRedSoft, kColRed,
                          sp.localMuted ? tr(es, "LOCAL MUTE", "MUTE LOCAL")
                                        : tr(es, "MIC MUTED", "SILENCIADO"),
                          kColRed);
            } else if (sp.speaking) {
                drawBadge(cx + (kCardW - 134) / 2, cy + 262, 134, 30,
                          kColGreenSoft, kColGreen, tr(es, "SPEAKING", "HABLANDO"), kColGreen);
            }

            if (!isSelf) {
                const int barX = cx + 44;
                const int barY = cy + 328;
                const int barW = kCardW - 88;
                drawRoundedRect(barX, barY, barW, 10, 5, pal.rail);
                const int fillW = static_cast<int>((static_cast<float>(std::max(0, std::min(200, sp.localVolume))) / 200.0f) * barW);
                if (fillW > 0) {
                    drawRoundedRect(barX, barY, std::max(8, fillW), 10, 5,
                                    sp.localMuted ? kColRed : pal.accent);
                }
                drawText(std::string(tr(es, "Volume: ", "Volumen: ")) + std::to_string(sp.localVolume) + "%  [L1/R1]",
                         barX, barY - 24, kColMuted, fontSmall_);
            } else {
                const std::string sub = tr(es, "Connected from PS4 (48 kHz Opus)", "Conectado desde PS4 (Opus 48 kHz)");
                const int sw = measureTextWidth(sub, fontSmall_);
                drawText(sub, cx + (kCardW - sw) / 2, cy + 322, kColSubtle, fontSmall_);
            }
        }
    }

    if (!state.bannerError.empty()) {
        drawRoundedRect(48, kHeight - 138, kWidth - 96, 42, 10, kColRedSoft);
        drawRoundedOutline(48, kHeight - 138, kWidth - 96, 42, 10, kColRed);
        drawText(state.bannerError, 66, kHeight - 128, kColText, fontSmall_, kWidth - 132);
    }

    // Bottom Dock with vector mic icon
    drawRect(0, kHeight - 84, kWidth, 84, pal.rail);
    drawRect(0, kHeight - 84, kWidth, 1, pal.hairline);
    drawRoundedRect(28, kHeight - 64, 240, 44, 22, snap.micMuted ? kColRedSoft : kColGreenSoft);
    drawRoundedOutline(28, kHeight - 64, 240, 44, 22, snap.micMuted ? kColRed : kColGreen);
    drawMicIcon(46, kHeight - 51, snap.micMuted, snap.micMuted ? kColRed : kColGreen);
    drawText(snap.micMuted ? tr(es, "MIC MUTED [Sq]", "MUTEADO [Cuad]")
                           : tr(es, "MIC LIVE [Square]", "ACTIVO [Cuad]"),
             76, kHeight - 52, snap.micMuted ? kColRed : kColGreen, fontSmall_);

    drawText(tr(es, "[D-Pad] Select   |   [L1/R1] User Vol   |   [Tri] Mute User   |   [X] Watch Stream   |   [R2] Go Live   |   [L2] Chat   |   [Circle] Leave Voice",
                "[D-Pad] Elegir   |   [L1/R1] Vol Usuario   |   [Tri] Mute Usuario   |   [X] Ver Stream   |   [R2] Go Live   |   [L2] Chat   |   [Circulo] Salir Voz"),
             298, kHeight - 51, kColMuted, fontSmall_, kWidth - 326);

    renderOverlays(state);
    SDL_RenderPresent(renderer_);
}

void AppUi::renderSettingsOverlay(const UiViewState& state) {
    const UiPalette pal = paletteForTheme(state.uiTheme);
    const bool es = state.uiSpanish;
    const float f = overlayFade_;
    const int slideY = static_cast<int>((1.0f - f) * 16.0f);

    drawRect(0, 0, kWidth, kHeight, SDL_Color{10, 11, 14, scaleAlpha(198, f)});

    constexpr int kBoxX = 390;
    const int kBoxY = 68 + slideY;
    constexpr int kBoxW = 1140;
    constexpr int kBoxH = 944;

    drawRoundedRect(kBoxX, kBoxY, kBoxW, kBoxH, 16, withAlpha(pal.modalBg, f));
    drawRoundedOutline(kBoxX, kBoxY, kBoxW, kBoxH, 16, withAlpha(pal.accent, f));

    drawGearIcon(kBoxX + 42, kBoxY + 32, withAlpha(pal.accentText, f));
    drawText(tr(es, "USER SETTINGS", "AJUSTES DE USUARIO"), kBoxX + 74, kBoxY + 26, withAlpha(kColText, f), fontTitle_);
    drawText(tr(es, "Saved to /data/pscordia/config.json — audio routing is automatic (UI + XMB + In-Game)",
                "Guardado en /data/pscordia/config.json — el audio es automatico (App + XMB + Juego)"),
             kBoxX + 42, kBoxY + 64, withAlpha(kColMuted, f), fontSmall_, kBoxW - 84);
    drawRect(kBoxX + 42, kBoxY + 94, kBoxW - 84, 1, withAlpha(pal.divider, f));

    struct SettingRow {
        const char* labelEn;
        const char* labelEs;
        std::string value;
        int style;  // 0=normal, 1=login/green, 2=save/accent, 3=daemon/amber, 4=theme swatches
    };

    const SettingRow rows[10] = {
        { "Interface Language", "Idioma de la Interfaz",
          es ? "Espanol (ES)" : "English (EN)", 0 },
        { "Theme & Accent Color", "Tema y Color de Acento",
          themeDisplayName(state.uiTheme, es), 4 },
        { "Voice Stage Grid (Auto-Open)", "Voice Stage Grid (Abrir automatico)",
          state.autoOpenStage ? tr(es, "ON (Show Grid on Join)", "SI (Mostrar Grid al entrar)")
                              : tr(es, "OFF (Stay in Chat)", "NO (Quedarse en Chat)"),
          0 },
        { "PS4 Audio Mode (Auto)", "Audio PS4 (Automatico)",
          tr(es, "Auto (UI + XMB + Game) — [X] Test", "Auto (App + XMB + Juego) — [X] Probar"), 0 },
        { "Go Live Stream Quality", "Calidad de Stream Go Live",
          streamQualityDisplayLabel(state.streamQuality, es), 0 },
        { "Start Microphone Muted", "Iniciar Microfono Silenciado",
          state.startMuted ? tr(es, "ON", "SI") : tr(es, "OFF", "NO"), 0 },
        { "PS4 Notifications (DMs / @mentions)", "Notificaciones PS4 (DMs / @menciones)",
          state.notificationsEnabled ? tr(es, "ON", "SI") : tr(es, "OFF", "NO"), 0 },
        { "Discord Account Login (Email / Wi-Fi QR)", "Iniciar sesion Discord (Correo / Wi-Fi QR)",
          tr(es, "Press [X]", "Pulsa [X]"), 1 },
        { "Background Daemon + In-Game Audio Plugin", "Daemon 2do Plano + Plugin Audio In-Game",
          state.installPendingRestart
              ? tr(es, "Updated! Restart PS4", "Actualizado! Reinicia PS4")
              : (state.daemonIsExternal
                    ? (!state.hasValidSnapshot
                          ? tr(es, "Checking daemon...", "Comprobando daemon...")
                          : (!state.snapshot.daveEnabled
                                ? tr(es, "NO DAVE! [X] Update", "SIN DAVE! [X] Actualizar")
                                : (state.daemonOutdated
                                      ? tr(es, "OUTDATED! [X] Update", "DESACTUALIZADO! [X] Actualizar")
                                      : (state.confirmDowngradeArmed
                                            ? tr(es, "Confirm downgrade [X]", "Confirmar bajar [X]")
                                            : (state.daemonNewer
                                                  ? tr(es, "Newer — [X] Downgrade", "Mas nuevo — [X] Bajar")
                                                  : tr(es, "Active — [X] Update", "Activo — [X] Actualizar"))))))
                    : (state.daemonConnected && !state.hasValidSnapshot
                          ? tr(es, "Checking daemon...", "Comprobando daemon...")
                          : tr(es, "[X] Install (GoldHEN FTP)", "[X] Instalar (FTP GoldHEN)"))),
          3 },
        { "Save & Apply Settings", "Guardar y Aplicar Ajustes",
          tr(es, "Press [X]", "Pulsa [X]"), 2 }
    };

    int ry = kBoxY + 106;
    for (int i = 0; i < 10; ++i) {
        const bool isSel = (state.selectedSettingIdx == i);
        const int rowH = 48;
        SDL_Color bg = isSel ? pal.hover : pal.card;
        SDL_Color borderCol = isSel ? pal.accent : pal.divider;
        if (rows[i].style == 1) {
            bg = isSel ? kColGreen : kColGreenSoft;
            borderCol = isSel ? kColText : kColGreen;
        } else if (rows[i].style == 2) {
            bg = isSel ? pal.accent : pal.accentSoft;
            borderCol = isSel ? kColText : pal.accent;
        } else if (rows[i].style == 3) {
            bg = isSel ? kColYellow : kColYellowSoft;
            borderCol = isSel ? kColText : kColYellow;
        }

        drawRoundedRect(kBoxX + 42, ry, kBoxW - 84, rowH, 10, withAlpha(bg, f));
        drawRoundedOutline(kBoxX + 42, ry, kBoxW - 84, rowH, 10, withAlpha(borderCol, f));

        const SDL_Color fg = (rows[i].style == 3 && isSel) ? SDL_Color{18, 19, 22, 255} : kColText;
        const SDL_Color valFg = (rows[i].style == 3 && isSel)
            ? SDL_Color{18, 19, 22, 255}
            : ((rows[i].style != 0 && rows[i].style != 4) ? kColText : pal.accentText);

        drawText(tr(es, rows[i].labelEn, rows[i].labelEs),
                 kBoxX + 66, ry + (rowH - 22) / 2, withAlpha(fg, f), fontRegular_, 500);

        if (rows[i].style == 4) {
            // 5 live theme color swatches + active ring
            static constexpr UiTheme kSwThemes[5] = {
                UiTheme::Blurple, UiTheme::Midnight, UiTheme::PsBlue, UiTheme::Emerald, UiTheme::Crimson
            };
            static constexpr SDL_Color kSwColors[5] = {
                { 88, 101, 242, 255 },
                { 108, 123, 255, 255 },
                { 0, 118, 224, 255 },
                { 31, 184, 120, 255 },
                { 229, 72, 77, 255 }
            };
            int sx = kBoxX + 594;
            const int sy = ry + rowH / 2;
            for (int ti = 0; ti < 5; ++ti) {
                if (state.uiTheme == kSwThemes[ti]) {
                    drawFilledCircle(sx, sy, 14, withAlpha(kColText, f));
                }
                drawFilledCircle(sx, sy, 10, withAlpha(kSwColors[ti], f));
                sx += 34;
            }
            drawText(rows[i].value, kBoxX + 778, ry + (rowH - 22) / 2, withAlpha(valFg, f), fontRegular_, 290);
        } else {
            drawText(rows[i].value, kBoxX + 610, ry + (rowH - 22) / 2, withAlpha(valFg, f), fontRegular_, 450);
        }
        ry += rowH + 8;
    }

    if (!state.settingsNotice.empty()) {
        const SDL_Color nBg = state.settingsNoticeIsError ? kColRedSoft : kColGreenSoft;
        const SDL_Color nFg = state.settingsNoticeIsError ? kColRed : kColGreen;
        drawRoundedRect(kBoxX + 42, kBoxY + kBoxH - 104, kBoxW - 84, 42, 8, withAlpha(nBg, f));
        drawRoundedOutline(kBoxX + 42, kBoxY + kBoxH - 104, kBoxW - 84, 42, 8, withAlpha(nFg, f));
        drawText(state.settingsNotice, kBoxX + 58, kBoxY + kBoxH - 93, withAlpha(nFg, f), fontSmall_, kBoxW - 116);
    }

    drawText(tr(es, "[Up/Down] Select   |   [Left/Right or X] Change / Test Chime   |   [Circle / L3] Close",
                "[Arriba/Abajo] Elegir   |   [Izq/Der o X] Cambiar / Probar Audio   |   [Circulo / L3] Cerrar"),
             kBoxX + 42, kBoxY + kBoxH - 42, withAlpha(kColSubtle, f), fontSmall_, kBoxW - 84);
}

void AppUi::renderQrLoginOverlay(const UiViewState& state) {
    const UiPalette pal = paletteForTheme(state.uiTheme);
    const bool es = state.uiSpanish;
    const auto& qa = state.qrAuth;
    const float f = overlayFade_;
    const int slideY = static_cast<int>((1.0f - f) * 20.0f);

    drawRect(0, 0, kWidth, kHeight, SDL_Color{12, 13, 16, scaleAlpha(220, f)});

    constexpr int kBoxX = 240;
    const int kBoxY = 120 + slideY;
    constexpr int kBoxW = 1440;
    constexpr int kBoxH = 830;

    drawRoundedRect(kBoxX, kBoxY, kBoxW, kBoxH, 18, withAlpha(pal.modalBg, f));
    drawRoundedOutline(kBoxX, kBoxY, kBoxW, kBoxH, 18, withAlpha(pal.accent, f));

    constexpr int kLeftX = kBoxX + 52;
    constexpr int kLeftW = 736;

    if (logoTex_) {
        SDL_Rect logoDst { kLeftX, kBoxY + 42, 52, 52 };
        SDL_RenderCopy(renderer_, logoTex_, nullptr, &logoDst);
    }
    drawText(tr(es, "Welcome back!", "Bienvenido de nuevo!"),
             kLeftX + 68, kBoxY + 42, withAlpha(kColText, f), fontTitle_);
    drawText(tr(es, "Sign in directly with your Discord email & password, or scan the Wi-Fi QR on the right.",
                "Inicia sesion directo con tu correo y contrasena de Discord, o escanea el QR por Wi-Fi."),
             kLeftX + 68, kBoxY + 76, withAlpha(kColMuted, f), fontSmall_, kLeftW - 68);

    drawText(tr(es, "EMAIL OR PHONE NUMBER   [Square to type]", "CORREO O TELEFONO   [Cuadrado para escribir]"),
             kLeftX, kBoxY + 150, withAlpha(kColMuted, f), fontSmall_);
    drawRoundedRect(kLeftX, kBoxY + 178, kLeftW, 56, 10, withAlpha(pal.rail, f));
    drawRoundedOutline(kLeftX, kBoxY + 178, kLeftW, 56, 10,
                       withAlpha(state.loginEmail.empty() ? pal.divider : pal.accent, f));
    drawText(state.loginEmail.empty()
                 ? tr(es, "Press [Square] to enter your email...", "Pulsa [Cuadrado] para escribir tu correo...")
                 : state.loginEmail,
             kLeftX + 18, kBoxY + 194,
             withAlpha(state.loginEmail.empty() ? kColSubtle : kColText, f), fontRegular_, kLeftW - 36);

    drawText(tr(es, "PASSWORD   [Triangle to type]", "CONTRASENA   [Triangulo para escribir]"),
             kLeftX, kBoxY + 260, withAlpha(kColMuted, f), fontSmall_);
    drawRoundedRect(kLeftX, kBoxY + 288, kLeftW, 56, 10, withAlpha(pal.rail, f));
    drawRoundedOutline(kLeftX, kBoxY + 288, kLeftW, 56, 10,
                       withAlpha(state.loginPassword.empty() ? pal.divider : pal.accent, f));
    std::string maskedPw;
    if (!state.loginPassword.empty()) {
        maskedPw.assign(std::min<size_t>(state.loginPassword.size(), 36), '*');
    }
    drawText(maskedPw.empty()
                 ? tr(es, "Press [Triangle] to enter your password...", "Pulsa [Triangulo] para escribir tu contrasena...")
                 : maskedPw,
             kLeftX + 18, kBoxY + 304,
             withAlpha(maskedPw.empty() ? kColSubtle : kColText, f), fontRegular_, kLeftW - 36);

    const bool readyToSign = !state.loginEmail.empty() && !state.loginPassword.empty();
    drawRoundedRect(kLeftX, kBoxY + 374, kLeftW, 58, 10,
                    withAlpha(readyToSign ? pal.accent : pal.accentSoft, f));
    const char* btnLabel = !state.loginMfaTicket.empty()
        ? tr(es, "[X] Enter 2FA Authenticator Code", "[X] Ingresar codigo 2FA (6 digitos)")
        : (state.loginBusy
               ? tr(es, "Signing in to Discord...", "Iniciando sesion en Discord...")
               : tr(es, "[X] Log In with Email & Password", "[X] Iniciar sesion con Correo y Contrasena"));
    const int btnW = measureTextWidth(btnLabel, fontRegular_);
    drawText(btnLabel, kLeftX + std::max(16, (kLeftW - btnW) / 2), kBoxY + 391,
             withAlpha(kColText, f), fontRegular_);

    const bool hasErr = state.loginStatusIsError && !state.loginStatusText.empty();
    const bool hasMsg = !state.loginStatusText.empty();
    drawRoundedRect(kLeftX, kBoxY + 462, kLeftW, 132, 12,
                    withAlpha(hasErr ? kColRedSoft : pal.card, f));
    drawRoundedOutline(kLeftX, kBoxY + 462, kLeftW, 132, 12,
                       withAlpha(hasErr ? kColRed : pal.divider, f));
    const std::string statusCopy = hasMsg
        ? state.loginStatusText
        : tr(es, "Your password is NEVER saved to disk — PSCordia only stores the session token returned by Discord. If Discord asks for a CAPTCHA on your IP, use the Wi-Fi QR on the right.",
             "Tu contrasena NUNCA se guarda en disco — PSCordia solo guarda el token de sesion de Discord. Si Discord pide CAPTCHA en tu IP, usa el QR por Wi-Fi de la derecha.");
    drawText(statusCopy, kLeftX + 20, kBoxY + 482,
             withAlpha(hasErr ? kColText : kColMuted, f), fontSmall_, kLeftW - 40);

    drawRect(kBoxX + 834, kBoxY + 48, 1, kBoxH - 128, withAlpha(pal.divider, f));

    constexpr int kRightX = kBoxX + 884;
    constexpr int kRightW = kBoxW - (kRightX - kBoxX) - 52;
    constexpr int kQrBoxS = 350;
    const int kQrBoxX = kRightX + (kRightW - kQrBoxS) / 2;
    const int kQrBoxY = kBoxY + 62;

    if (qa.status == RemoteAuthStatus::ReadyForScan && qa.qrSize > 0 &&
        qa.qrModules.size() >= static_cast<size_t>(qa.qrSize * qa.qrSize)) {
        drawRoundedRect(kQrBoxX, kQrBoxY, kQrBoxS, kQrBoxS, 16, SDL_Color{255, 255, 255, scaleAlpha(255, f)});
        const int quietPad = 26;
        const int avail = kQrBoxS - quietPad * 2;
        const int cell = std::max(1, avail / qa.qrSize);
        const int qrPx = cell * qa.qrSize;
        const int offX = kQrBoxX + (kQrBoxS - qrPx) / 2;
        const int offY = kQrBoxY + (kQrBoxS - qrPx) / 2;

        SDL_SetRenderDrawColor(renderer_, 18, 19, 22, scaleAlpha(255, f));
        for (int y = 0; y < qa.qrSize; ++y) {
            for (int x = 0; x < qa.qrSize; ++x) {
                if (qa.qrModules[static_cast<size_t>(y * qa.qrSize + x)]) {
                    SDL_Rect modRect { offX + x * cell, offY + y * cell, cell, cell };
                    SDL_RenderFillRect(renderer_, &modRect);
                }
            }
        }
    } else {
        drawRoundedRect(kQrBoxX, kQrBoxY, kQrBoxS, kQrBoxS, 16, withAlpha(pal.card, f));
        drawRoundedOutline(kQrBoxX, kQrBoxY, kQrBoxS, kQrBoxS, 16, withAlpha(pal.divider, f));
        drawText(qa.status == RemoteAuthStatus::Success
                     ? tr(es, "Signed in!", "Sesion iniciada!")
                     : tr(es, "Starting Wi-Fi QR...", "Iniciando QR Wi-Fi..."),
                 kQrBoxX + 74, kQrBoxY + 158, withAlpha(kColText, f), fontRegular_);
    }

    const char* qrTitle = tr(es, "Log in with Wi-Fi QR Code", "Iniciar sesion con QR Wi-Fi");
    const int qtW = measureTextWidth(qrTitle, fontTitle_);
    drawText(qrTitle, kRightX + std::max(0, (kRightW - qtW) / 2), kQrBoxY + kQrBoxS + 26,
             withAlpha(kColText, f), fontTitle_);

    if (!qa.qrUrl.empty()) {
        const int uW = measureTextWidth(qa.qrUrl, fontRegular_);
        drawText(qa.qrUrl, kRightX + std::max(0, (kRightW - uW) / 2), kQrBoxY + kQrBoxS + 68,
                 withAlpha(pal.accentText, f), fontRegular_);
    }

    drawText(tr(es, "Scan with your phone camera (or open the URL on PC on the same Wi-Fi). Zero FTP and zero Discord CAPTCHA.",
                "Escanea con la camara de tu telefono (o abre el link en tu PC en el mismo Wi-Fi). Sin FTP ni CAPTCHA."),
             kRightX + 12, kQrBoxY + kQrBoxS + 108, withAlpha(kColMuted, f), fontSmall_, kRightW - 24);

    drawRect(kBoxX + 48, kBoxY + kBoxH - 68, kBoxW - 96, 1, withAlpha(pal.divider, f));
    drawText(tr(es, "[Square] Email   |   [Triangle] Password   |   [X] Log In   |   [R1] Refresh QR   |   [Circle] Close",
                "[Cuadrado] Correo   |   [Triangulo] Contrasena   |   [X] Entrar   |   [R1] Renovar QR   |   [Circulo] Cerrar"),
             kBoxX + 48, kBoxY + kBoxH - 46, withAlpha(kColSubtle, f), fontSmall_, kBoxW - 96);
}

void AppUi::renderOverlays(const UiViewState& state) {
    const UiPalette pal = paletteForTheme(state.uiTheme);
    const auto& snap = state.snapshot;
    const bool es = state.uiSpanish;
    const float f = overlayFade_;
    const int slideY = static_cast<int>((1.0f - f) * 16.0f);

    if (state.showQrLoginOverlay) {
        renderQrLoginOverlay(state);
        return;
    }

    if (state.showSettingsOverlay) {
        renderSettingsOverlay(state);
        return;
    }

    if (state.showStreamOverlay && !state.showLogOverlay) {
        drawRect(0, 0, kWidth, kHeight, SDL_Color{10, 11, 14, scaleAlpha(190, f)});
        drawRoundedRect(300, 160 + slideY, 1320, 740, 16, withAlpha(pal.modalBg, f));
        drawRoundedOutline(300, 160 + slideY, 1320, 740, 16, withAlpha(pal.accent, f));
        drawText(tr(es, "AVAILABLE STREAMS (Press [X] for Spotlight)",
                    "STREAMS DISPONIBLES (Pulsa [X] para Spotlight)"),
                 340, 192 + slideY, withAlpha(kColText, f), fontTitle_, 1240);

        if (snap.availableStreams.empty()) {
            drawText(tr(es, "No active streams detected in this server.",
                        "No hay streams activos detectados en este servidor."),
                     340, 290 + slideY, withAlpha(kColYellow, f), fontRegular_, 1240);
            drawText(tr(es, "If a friend is already streaming, make sure you are in the same server or ask them to restart Go Live.",
                        "Si un amigo ya estaba transmitiendo, verifica que este en el mismo servidor o reinicia su stream."),
                     340, 340 + slideY, withAlpha(kColMuted, f), fontRegular_, 1240);
            drawText(tr(es, "[R2 / Square / Circle] Close", "[R2 / Cuadrado / Circulo] Cerrar"),
                     340, 844 + slideY, withAlpha(kColSubtle, f), fontSmall_, 1240);
        } else {
            int sy = 264 + slideY;
            for (size_t i = 0; i < snap.availableStreams.size() && sy < 800 + slideY; ++i) {
                const auto& st = snap.availableStreams[i];
                const bool isSel = (static_cast<int>(i) == state.selectedStreamIdx);
                drawRoundedRect(340, sy, 1240, 56, 10, withAlpha(isSel ? pal.accent : pal.card, f));
                const bool sameChan = (!st.channelId.empty() && st.channelId == snap.voiceChannelId);
                const std::string rowText = "@" + (st.username.empty() ? st.userId : st.username) +
                    (sameChan ? tr(es, "   [IN YOUR CHANNEL]", "   [EN TU CANAL]") : "");
                drawText(rowText, 368, sy + 16, withAlpha(kColText, f), fontRegular_, 1180);
                sy += 68;
            }
            drawText(tr(es, "[Up/Down] Select   |   [X] Watch in Spotlight   |   [Circle / R2] Close",
                        "[Arriba/Abajo] Elegir   |   [X] Ver en Spotlight   |   [Circulo / R2] Cerrar"),
                     340, 844 + slideY, withAlpha(kColSubtle, f), fontSmall_, 1240);
        }
    }

    if (state.showLogOverlay) {
        drawRect(0, 0, kWidth, kHeight, SDL_Color{10, 11, 14, scaleAlpha(200, f)});
        drawRoundedRect(100, 84 + slideY, kWidth - 200, kHeight - 168, 16, withAlpha(pal.rail, f));
        drawRoundedOutline(100, 84 + slideY, kWidth - 200, kHeight - 168, 16, withAlpha(pal.accent, f));
        drawText(tr(es, "DAEMON / UI LOGS (Press [OPTIONS] or [Circle] to close)",
                    "LOGS DEL DAEMON / UI (Pulsa [OPTIONS] o [Circulo] para cerrar)"),
                 132, 108 + slideY, withAlpha(kColYellow, f), fontTitle_);

        int ly = 158 + slideY;
        const size_t nLogs = snap.recentLogs.size();
        const size_t first = nLogs > 35 ? (nLogs - 35) : 0;
        for (size_t i = first; i < nLogs && ly < kHeight - 106 + slideY; ++i) {
            drawText(snap.recentLogs[i], 132, ly, withAlpha(kColBody, f), fontSmall_, kWidth - 264);
            ly += 22;
        }
    }
}

void AppUi::render(const UiViewState& state, const AvatarCache* avatars, const ChatImageCache* chatImages) {
    if (!renderer_) return;
    ++renderFrameIdx_;

    const UiPalette pal = paletteForTheme(state.uiTheme);
    animTime_ = (state.demoAnimTimeOverride >= 0.0f)
        ? state.demoAnimTimeOverride
        : (static_cast<float>(SDL_GetTicks64()) / 1000.0f);

    const auto& snap = state.snapshot;
    const bool es = state.uiSpanish;

    smoothMicRms_ = (state.demoAnimTimeOverride >= 0.0f)
        ? snap.micRms
        : ((snap.micRms > smoothMicRms_)
               ? lerpF(smoothMicRms_, snap.micRms, 0.45f)
               : lerpF(smoothMicRms_, snap.micRms, 0.16f));
    smoothRxRms_ = (state.demoAnimTimeOverride >= 0.0f)
        ? snap.rxRms
        : ((snap.rxRms > smoothRxRms_)
               ? lerpF(smoothRxRms_, snap.rxRms, 0.45f)
               : lerpF(smoothRxRms_, snap.rxRms, 0.16f));

    const bool hasOverlay = state.showQrLoginOverlay || state.showSettingsOverlay ||
                            state.showStreamOverlay || state.showLogOverlay;
    if (hasOverlay) {
        if (state.demoOverlayFadeOverride >= 0.0f) {
            overlayFade_ = state.demoOverlayFadeOverride;
        } else {
            if (!lastHadOverlay_) overlayFade_ = 0.0f;
            overlayFade_ = std::min(1.0f, overlayFade_ + 0.14f);
        }
    } else {
        overlayFade_ = 0.0f;
    }
    lastHadOverlay_ = hasOverlay;

    if (state.spotlightMode) {
        renderSpotlight(state);
        return;
    }
    if (state.voiceStageMode && snap.voiceStatus != VoiceStatus::Disconnected) {
        renderVoiceStageGrid(state, avatars);
        return;
    }

    // --------------------------------------------------------------------------
    // Modern 4-Column Discord Desktop Layout (1920 x 1080)
    //   Col 1: Server Rail        (x = 0..86)
    //   Col 2: Channels / DMs     (x = 86..410) + Voice Card + User Dock
    //   Col 3: Chat Canvas        (x = 410..1664 or 1920)
    //   Col 4: Members / In Voice (x = 1664..1920, when enabled in a server)
    //   Footer: Slim DS4 Bar      (y = 1042..1080)
    // --------------------------------------------------------------------------
    const bool viewingDms = (snap.activeGuildId == "@me");
    const bool showMembers = !viewingDms && state.showMembersPanel &&
                             (!snap.speakers.empty() || !snap.messages.empty());

    constexpr int kRailW = 86;
    constexpr int kSideW = 324;
    constexpr int kMembersW = 256;
    constexpr int kChatX = kRailW + kSideW;
    const int kChatW = kWidth - kChatX - (showMembers ? kMembersW : 0);
    constexpr int kTopBarH = 60;
    constexpr int kFooterH = 38;
    constexpr int kBodyBottom = kHeight - kFooterH;

    SDL_SetRenderDrawColor(renderer_, pal.chat.r, pal.chat.g, pal.chat.b, 255);
    SDL_RenderClear(renderer_);

    drawRect(0, 0, kRailW, kBodyBottom, pal.rail);
    drawRect(kRailW, 0, kSideW, kBodyBottom, pal.sidebar);
    drawRect(kChatX, 0, kChatW, kBodyBottom, pal.chat);

    // --------------------------------------------------------------------------
    // Column 1: Server Rail
    // --------------------------------------------------------------------------
    constexpr int kIconSize = 52;
    constexpr int kIconX = (kRailW - kIconSize) / 2;
    constexpr int kDmY = 16;

    const bool dmSelected = (state.selectedGuildIdx == 0);
    const bool dmActive = (snap.activeGuildId == "@me");
    const int dmRadius = (dmSelected || dmActive) ? 16 : 26;

    float targetRailY = static_cast<float>(kDmY + kIconSize / 2);

    drawRoundedRect(kIconX, kDmY, kIconSize, kIconSize, dmRadius,
                    (dmSelected || dmActive) ? pal.accent : pal.chat);
    if (dmSelected && state.activePane == UiPane::Guilds) {
        drawRoundedOutline(kIconX - 2, kDmY - 2, kIconSize + 4, kIconSize + 4, dmRadius + 2, kColText);
    }
    if (logoTex_) {
        SDL_Rect ld { kIconX + 8, kDmY + 8, kIconSize - 16, kIconSize - 16 };
        SDL_RenderCopy(renderer_, logoTex_, nullptr, &ld);
    } else {
        drawText("DM", kIconX + 10, kDmY + 14, kColText, fontRegular_);
    }

    drawRoundedRect((kRailW - 34) / 2, kDmY + kIconSize + 12, 34, 2, 1, pal.divider);

    const int guildAreaTop = kDmY + kIconSize + 26;
    constexpr int kGuildStep = 64;
    const int maxVisibleGuilds = std::max(1, (kBodyBottom - 16 - guildAreaTop) / kGuildStep);
    const int selRealGuild = std::max(0, state.selectedGuildIdx - 1);
    const int guildStart = std::max(0, selRealGuild - maxVisibleGuilds + 2);

    std::string hoveredServerTooltip;
    int hoveredTooltipY = kDmY + 10;
    if (dmSelected) {
        hoveredServerTooltip = tr(es, "Direct Messages", "Mensajes Directos");
        hoveredTooltipY = kDmY + 10;
    }

    int gy = guildAreaTop;
    for (size_t i = static_cast<size_t>(guildStart);
         i < snap.guilds.size() && gy + kIconSize < kBodyBottom - 8; ++i) {
        const int railIdx = static_cast<int>(i) + 1;
        const bool isSel = (state.selectedGuildIdx == railIdx);
        const bool isAct = (snap.guilds[i].id == snap.activeGuildId);
        const int radius = (isSel || isAct) ? 16 : 26;

        if (isSel) {
            targetRailY = static_cast<float>(gy + kIconSize / 2);
            hoveredServerTooltip = snap.guilds[i].name;
            hoveredTooltipY = gy + 10;
        }

        const SDL_Color gCol = (isSel || isAct) ? pal.accent : avatarColorForId(snap.guilds[i].id);
        drawRoundedRect(kIconX, gy, kIconSize, kIconSize, radius, gCol);
        if (isSel && state.activePane == UiPane::Guilds) {
            drawRoundedOutline(kIconX - 2, gy - 2, kIconSize + 4, kIconSize + 4, radius + 2, kColText);
        }
        if (isAct && !isSel) {
            drawRoundedRect(0, gy + 15, 4, 22, 2, kColMuted);
        }

        const std::string ini = guildInitials(snap.guilds[i].name);
        const int iniW = measureTextWidth(ini, fontRegular_);
        drawText(ini, kIconX + (kIconSize - iniW) / 2, gy + 15, kColText, fontRegular_);
        gy += kGuildStep;
    }

    if (!animInitialized_ || state.demoAnimTimeOverride >= 0.0f) {
        animGuildY_ = targetRailY;
    } else {
        animGuildY_ = lerpF(animGuildY_, targetRailY, 0.28f);
    }
    const int pillH = (state.activePane == UiPane::Guilds) ? 40 : 22;
    drawRoundedRect(0, static_cast<int>(animGuildY_) - pillH / 2, 5, pillH, 2, kColText);

    // --------------------------------------------------------------------------
    // Column 2: Channels / DMs Sidebar + Inline VC Members + Voice Card + User Dock
    // --------------------------------------------------------------------------
    std::string sideHeader = tr(es, "Direct Messages", "Mensajes Directos");
    if (snap.activeGuildId != "@me" && !snap.activeGuildId.empty()) {
        for (const auto& g : snap.guilds) {
            if (g.id == snap.activeGuildId) {
                sideHeader = g.name;
                break;
            }
        }
    } else if (snap.activeGuildId.empty() && !snap.guilds.empty() && state.selectedGuildIdx > 0 &&
               state.selectedGuildIdx <= static_cast<int>(snap.guilds.size())) {
        sideHeader = snap.guilds[static_cast<size_t>(state.selectedGuildIdx - 1)].name;
    }
    drawText(truncateLabel(sideHeader, 23), kRailW + 18, 18, kColText, fontRegular_, kSideW - 36);
    drawRect(kRailW, kTopBarH - 1, kSideW, 1, pal.hairline);

    constexpr int kUserBarH = 74;
    const int kUserBarY = kBodyBottom - kUserBarH;
    const bool showVoiceDock = (snap.voiceStatus != VoiceStatus::Disconnected);
    constexpr int kVoiceDockH = 128;
    const int kChanListBottom = showVoiceDock ? (kUserBarY - kVoiceDockH - 8) : (kUserBarY - 8);

    constexpr int kChanStep = 42;
    const int chanTop = kTopBarH + 10;
    const int maxVisibleChans = std::max(1, (kChanListBottom - chanTop) / kChanStep);
    const int chanStart = std::max(0, state.selectedChannelIdx - maxVisibleChans + 3);

    int cy = chanTop;
    bool drewTextHeader = false;
    bool drewVoiceHeader = false;

    for (size_t i = static_cast<size_t>(chanStart);
         i < snap.channels.size() && cy + 36 < kChanListBottom; ++i) {
        const auto& ch = snap.channels[i];
        const bool isSel = (static_cast<int>(i) == state.selectedChannelIdx);
        const bool isVoiceNow = (ch.isVoiceLike() && ch.id == snap.voiceChannelId);
        const bool isActiveText = (!ch.isVoiceLike() && ch.id == snap.activeChannelId);

        // Clean Discord-style uppercase section headers when viewing a server
        if (!viewingDms && ch.type != ChannelType::DM && ch.type != ChannelType::GroupDM) {
            if (!ch.isVoiceLike() && !drewTextHeader && cy + 26 < kChanListBottom) {
                drawText(tr(es, "v  TEXT CHANNELS", "v  CANALES DE TEXTO"), kRailW + 16, cy + 4, kColSubtle, fontSmall_);
                cy += 26;
                drewTextHeader = true;
            } else if (ch.isVoiceLike() && !drewVoiceHeader && cy + 30 < kChanListBottom) {
                cy += (drewTextHeader ? 10 : 0);
                drawText(tr(es, "v  VOICE CHANNELS", "v  CANALES DE VOZ"), kRailW + 16, cy + 4, kColSubtle, fontSmall_);
                cy += 26;
                drewVoiceHeader = true;
            }
        }
        if (cy + 36 >= kChanListBottom) break;

        if (isSel) {
            const SDL_Color hiBg = (state.activePane == UiPane::Channels) ? pal.hover : pal.userBar;
            drawRoundedRect(kRailW + 10, cy, kSideW - 20, 36, 8, hiBg);
            if (state.activePane == UiPane::Channels) {
                drawRoundedRect(kRailW + 10, cy + 6, 4, 24, 2, pal.accent);
            }
        } else if (isActiveText || isVoiceNow) {
            drawRoundedRect(kRailW + 10, cy, kSideW - 20, 36, 8, pal.userBar);
        }

        if (viewingDms || ch.type == ChannelType::DM || ch.type == ChannelType::GroupDM) {
            const bool isGroupDm = (ch.type == ChannelType::GroupDM);
            std::string dmLabel = cleanDiscordTextForFont(ch.name);
            if (dmLabel.empty()) dmLabel = ch.name;
            if (dmLabel.empty()) dmLabel = isGroupDm ? "Group DM" : "DM";

            std::string ini = isGroupDm ? "G" : "@";
            for (unsigned char c : dmLabel) {
                if (c < 128 && std::isalnum(c)) {
                    ini.assign(1, static_cast<char>(std::toupper(c)));
                    break;
                }
            }

            drawFilledCircle(kRailW + 30, cy + 18, 13, isGroupDm ? pal.accentSoft : avatarColorForId(ch.id));
            drawText(ini, kRailW + 25, cy + 9, isGroupDm ? pal.accentText : kColText, fontSmall_);
            if (isGroupDm) {
                drawText(truncateLabel(dmLabel, 16), kRailW + 52, cy + 8,
                         (isSel || isActiveText) ? kColText : kColMuted, fontRegular_);
                drawBadge(kRailW + kSideW - 60, cy + 8, 44, 20, pal.accentSoft, pal.accent, "GRP", pal.accentText);
            } else {
                drawText(truncateLabel(dmLabel, 20), kRailW + 52, cy + 8,
                         (isSel || isActiveText) ? kColText : kColMuted, fontRegular_);
            }
        } else {
            const SDL_Color glyphCol = isVoiceNow ? kColGreen : (isSel ? kColBody : kColSubtle);
            if (ch.isVoiceLike()) {
                drawSpeakerIcon(kRailW + 20, cy + 9, glyphCol);
            } else {
                drawHashIcon(kRailW + 20, cy + 9, glyphCol);
            }
            std::string cname = cleanDiscordTextForFont(ch.name);
            if (cname.empty()) cname = ch.name;
            drawText(truncateLabel(cname, 21), kRailW + 46, cy + 7,
                     isVoiceNow ? kColGreen : ((isSel || isActiveText) ? kColText : kColMuted),
                     fontRegular_);
        }
        cy += kChanStep;

        // Inline connected peers right under the active Voice Channel (classic Discord feel!)
        if (isVoiceNow && !snap.speakers.empty()) {
            const size_t maxInline = std::min<size_t>(snap.speakers.size(), 4);
            for (size_t p = 0; p < maxInline && cy + 28 < kChanListBottom; ++p) {
                const auto& sp = snap.speakers[p];
                const int pax = kRailW + 48;
                const int pay = cy + 14;
                if (sp.speaking) {
                    drawFilledCircle(pax, pay, 12, kColGreen);
                }
                SDL_Texture* avTex = avatars ? avatars->get(sp.userId) : nullptr;
                if (avTex) {
                    SDL_Rect dst { pax - 10, pay - 10, 20, 20 };
                    SDL_RenderCopy(renderer_, avTex, nullptr, &dst);
                } else {
                    drawFilledCircle(pax, pay, 10, avatarColorForId(sp.userId));
                }
                const std::string pnm = truncateLabel(
                    sp.displayName.empty() ? std::string(tr(es, "Participant", "Participante")) : sp.displayName, 17);
                drawText(pnm, kRailW + 66, cy + 4, sp.speaking ? kColText : kColMuted, fontSmall_, kSideW - 122);
                if (sp.selfStream) {
                    drawBadge(kRailW + kSideW - 66, cy + 4, 52, 20, kColRed, kColRed, "LIVE", kColText);
                } else if (sp.selfMute || sp.localMuted) {
                    drawMicIcon(kRailW + kSideW - 34, cy + 5, true, kColSubtle);
                }
                cy += 30;
            }
            cy += 4;
        }
    }

    if (snap.channels.empty() && state.daemonConnected && snap.gatewayStatus == ConnectionStatus::Connected) {
        drawText(viewingDms
                     ? tr(es, "No DMs found yet.", "Sin mensajes directos.")
                     : tr(es, "Select a server with [X]", "Elige un servidor con [X]"),
                 kRailW + 20, chanTop + 12, kColSubtle, fontSmall_, kSideW - 40);
    }

    // Discord Voice Connected Card
    if (showVoiceDock) {
        const int vY = kUserBarY - kVoiceDockH;
        drawRect(kRailW, vY, kSideW, kVoiceDockH, pal.userBar);
        drawRect(kRailW, vY, kSideW, 1, pal.hairline);
        drawSpeakerIcon(kRailW + 16, vY + 14,
                        snap.voiceStatus == VoiceStatus::Connected ? kColGreen : kColYellow);
        drawText(localizedVoiceStatus(snap.voiceStatus, es), kRailW + 40, vY + 12,
                 snap.voiceStatus == VoiceStatus::Connected ? kColGreen : kColYellow, fontRegular_);
        if (snap.daveActive) {
            drawBadge(kRailW + kSideW - 86, vY + 12, 70, 22, kColGreenSoft, kColGreen, "DAVE", kColGreen);
        }
        if (!snap.voiceChannelName.empty()) {
            drawText(truncateLabel(snap.voiceChannelName, 26), kRailW + 16, vY + 41, kColMuted, fontSmall_);
        }
        drawRoundedRect(kRailW + 16, vY + 69, kSideW - 32, 8, 4, pal.rail);
        const int mw = static_cast<int>(std::min(1.0f, smoothMicRms_ * 5.0f) * (kSideW - 32));
        if (mw > 0 && !snap.micMuted) {
            drawRoundedRect(kRailW + 16, vY + 69, std::max(8, mw), 8, 4, kColGreen);
        }
        const std::string vHint = !snap.availableStreams.empty()
            ? (std::string("LIVE @") + snap.availableStreams[0].username + "  [Sq]")
            : tr(es, "[L2] Stage Grid   |   [Circ] Leave", "[L2] Stage Grid   |   [Circ] Salir");
        drawText(vHint, kRailW + 16, vY + 90,
                 !snap.availableStreams.empty() ? kColGreen : kColSubtle, fontSmall_, kSideW - 32);
    }

    // Bottom Discord User Bar with crisp vector Mic & Gear icons
    drawRect(kRailW, kUserBarY, kSideW, kUserBarH, pal.userBar);
    drawRect(kRailW, kUserBarY, kSideW, 1, pal.hairline);

    const int selfAvX = kRailW + 34;
    const int selfAvY = kUserBarY + 37;
    SDL_Texture* selfTex = (avatars && !snap.selfUser.id.empty()) ? avatars->get(snap.selfUser.id) : nullptr;
    if (selfTex) {
        SDL_Rect dst { selfAvX - 20, selfAvY - 20, 40, 40 };
        SDL_RenderCopy(renderer_, selfTex, nullptr, &dst);
    } else {
        drawFilledCircle(selfAvX, selfAvY, 20,
                         snap.selfUser.id.empty() ? pal.accent : avatarColorForId(snap.selfUser.id));
        std::string si = snap.selfUser.username.empty() ? "P" : snap.selfUser.username.substr(0, 1);
        si[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(si[0])));
        drawText(si, selfAvX - 6, selfAvY - 12, kColText, fontRegular_);
    }
    const bool gwOk = (snap.gatewayStatus == ConnectionStatus::Connected);
    const bool gwErr = (snap.gatewayStatus == ConnectionStatus::Error);
    drawFilledCircle(selfAvX + 15, selfAvY + 15, 8, pal.userBar);
    drawFilledCircle(selfAvX + 15, selfAvY + 15, 5, gwOk ? kColGreen : (gwErr ? kColRed : kColYellow));

    std::string selfDisp = snap.selfUser.globalName.empty() ? snap.selfUser.username : snap.selfUser.globalName;
    if (selfDisp.empty()) selfDisp = tr(es, "Not signed in", "Sin sesion");
    drawText(truncateLabel(selfDisp, 14), kRailW + 64, kUserBarY + 16, kColText, fontRegular_);
    drawText(localizedConnStatus(snap.gatewayStatus, es), kRailW + 64, kUserBarY + 42,
             gwOk ? kColGreen : (gwErr ? kColRed : kColMuted), fontSmall_);

    drawRoundedRect(kRailW + kSideW - 94, kUserBarY + 19, 36, 36, 8,
                    snap.micMuted ? kColRedSoft : pal.sidebar);
    drawMicIcon(kRailW + kSideW - 85, kUserBarY + 28, snap.micMuted,
                snap.micMuted ? kColRed : kColBody);
    drawRoundedRect(kRailW + kSideW - 50, kUserBarY + 19, 36, 36, 8, pal.sidebar);
    drawGearIcon(kRailW + kSideW - 41, kUserBarY + 28, kColMuted);

    // --------------------------------------------------------------------------
    // Column 3: Main Discord Chat Canvas
    // --------------------------------------------------------------------------
    drawRect(kChatX, 0, kWidth - kChatX, kTopBarH, pal.chat);
    drawRect(kChatX, kTopBarH - 1, kWidth - kChatX, 1, pal.hairline);

    std::string activeChanName;
    bool activeIsDm = viewingDms;
    for (const auto& ch : snap.channels) {
        if (ch.id == snap.activeChannelId) {
            activeChanName = ch.name;
            activeIsDm = (ch.type == ChannelType::DM || ch.type == ChannelType::GroupDM);
            break;
        }
    }
    if (activeChanName.empty()) {
        drawText(tr(es, "Select a server or Direct Message", "Selecciona un servidor o Mensaje Directo"),
                 kChatX + 24, 18, kColSubtle, fontRegular_);
    } else {
        std::string cleanTopChan = cleanDiscordTextForFont(activeChanName);
        if (cleanTopChan.empty()) cleanTopChan = activeChanName;
        if (activeIsDm) {
            drawText("@", kChatX + 24, 15, kColMuted, fontTitle_);
        } else {
            drawHashIcon(kChatX + 24, 21, kColMuted);
        }
        drawText(cleanTopChan, kChatX + 52, 18, kColText, fontRegular_, 480);
    }

    // Right status badges inside Top Bar
    if (snap.streamStatus == StreamStatus::Broadcasting) {
        const std::string liveLabel = snap.activeStreamLabel.empty()
            ? std::string(tr(es, "LIVE [R2]", "EN VIVO [R2]"))
            : truncateLabel(std::string(tr(es, "LIVE ", "VIVO ")) + snap.activeStreamLabel + " [R2]", 28);
        drawBadge(kWidth - 838, 14, 276, 32, kColRedSoft, kColRed, liveLabel, kColRed);
    } else if (snap.streamStatus == StreamStatus::Connecting && !state.watchingStreamRequested) {
        drawBadge(kWidth - 716, 14, 154, 32, kColYellowSoft, kColYellow,
                  tr(es, "GO LIVE...", "INICIANDO..."), kColYellow);
    } else if (snap.voiceStatus == VoiceStatus::Connected) {
        drawBadge(kWidth - 716, 14, 154, 32, pal.hover, pal.accent,
                  tr(es, "[R2] Go Live", "[R2] Go Live"), pal.accentText);
    } else if (snap.voiceStatus == VoiceStatus::Disconnected && snap.activeGuildId == "@me" &&
               (!snap.activeChannelId.empty() || !snap.channels.empty())) {
        drawBadge(kWidth - 716, 14, 154, 32, kColGreenSoft, kColGreen,
                  tr(es, "[L2] Call", "[L2] Llamar"), kColGreen);
    }
    const bool checkingDaemon = state.daemonConnected && !state.hasValidSnapshot;
    const bool daemonMissingDave = state.hasValidSnapshot && state.daemonConnected && !snap.daveEnabled;
    const bool daemonNeedsUpdate = !state.installPendingRestart &&
                                   (daemonMissingDave || (state.daemonIsExternal && state.daemonOutdated));
    SDL_Color dmnBg = kColRedSoft;
    SDL_Color dmnBd = kColRed;
    SDL_Color dmnFg = kColRed;
    const char* dmnText = tr(es, "Connecting...", "Conectando...");
    if (state.installPendingRestart) {
        dmnBg = kColGreenSoft; dmnBd = kColGreen; dmnFg = kColGreen;
        dmnText = tr(es, "Restart PS4", "Reiniciar PS4");
    } else if (checkingDaemon) {
        dmnBg = kColYellowSoft; dmnBd = kColYellow; dmnFg = kColYellow;
        dmnText = tr(es, "Checking...", "Comprobando...");
    } else if (daemonMissingDave) {
        dmnBg = kColRedSoft; dmnBd = kColRed; dmnFg = kColRed;
        dmnText = tr(es, "No DAVE! [L3]", "Sin DAVE! [L3]");
    } else if (daemonNeedsUpdate) {
        dmnBg = kColYellowSoft; dmnBd = kColYellow; dmnFg = kColYellow;
        dmnText = tr(es, "Update Daemon [L3]", "Act. Daemon [L3]");
    } else if (state.daemonIsExternal) {
        dmnBg = kColGreenSoft; dmnBd = kColGreen; dmnFg = kColGreen;
        dmnText = tr(es, "Daemon: Active", "Daemon: Activo");
    } else if (state.daemonConnected) {
        dmnBg = kColYellowSoft; dmnBd = kColYellow; dmnFg = kColYellow;
        dmnText = tr(es, "Embedded Mode", "Modo Embebido");
    }
    drawBadge(kWidth - 548, 14, 186, 32, dmnBg, dmnBd, dmnText, dmnFg);
    drawBadge(kWidth - 348, 14, 166, 32, pal.hover, pal.divider,
              tr(es, "[R3] Login", "[R3] Sesion"), kColText);
    drawBadge(kWidth - 168, 14, 144, 32, pal.hover, pal.divider,
              tr(es, "[OPT] Logs", "[OPT] Logs"), kColMuted);

    const int chatTopY = kTopBarH + 8;
    const int inputBarY = kBodyBottom - 68;

    if (!state.daemonConnected) {
        drawRoundedRect(kChatX + 44, chatTopY + 32, kChatW - 88, 156, 14, pal.sidebar);
        drawRoundedOutline(kChatX + 44, chatTopY + 32, kChatW - 88, 156, 14, kColYellow);
        drawText(tr(es, "Starting PSCordia Engine...", "Iniciando motor de PSCordia..."),
                 kChatX + 70, chatTopY + 56, kColYellow, fontTitle_);
        drawText(tr(es, "Looking for background daemon (PSCD00002). If not installed, embedded mode starts automatically in 5 seconds (install PSCD00002 anytime from [L3] Settings).",
                    "Buscando daemon en segundo plano (PSCD00002). Si no esta instalado, modo embebido inicia en 5 segundos (puedes instalar PSCD00002 desde [L3] Ajustes)."),
                 kChatX + 70, chatTopY + 102, kColMuted, fontRegular_, kChatW - 140);
    } else if (!snap.configLoaded && !snap.configError.empty()) {
        drawRoundedRect(kChatX + 44, chatTopY + 32, kChatW - 88, 168, 14, pal.sidebar);
        drawRoundedOutline(kChatX + 44, chatTopY + 32, kChatW - 88, 168, 14, pal.accent);
        drawText(tr(es, "Sign in to Discord", "Inicia sesion en Discord"),
                 kChatX + 70, chatTopY + 54, kColText, fontTitle_);
        drawText(tr(es, "Press [R3] to sign in with your Discord Email & Password or Wi-Fi QR Code — no FTP needed.",
                    "Pulsa [R3] para iniciar sesion con tu correo y contrasena de Discord o QR por Wi-Fi — sin FTP."),
                 kChatX + 70, chatTopY + 98, pal.accentText, fontRegular_, kChatW - 140);
        drawText(snap.configError, kChatX + 70, chatTopY + 146, kColSubtle, fontSmall_, kChatW - 140);
    } else if (!snap.messages.empty()) {
        SDL_Rect chatClip { kChatX, chatTopY, kChatW, inputBarY - chatTopY - 8 };
        SDL_RenderSetClipRect(renderer_, &chatClip);

        int my = inputBarY - 18;
        const int total = static_cast<int>(snap.messages.size());
        const int startIdx = std::max(0, std::min(total - 1, total - 1 - state.messageScrollOffset));
        const int msgTextW = kChatW - 138;

        for (int i = startIdx; i >= 0 && my > chatTopY + 12; --i) {
            const auto& msg = snap.messages[static_cast<size_t>(i)];
            const bool grouped = (i > 0 &&
                                  !msg.authorId.empty() &&
                                  snap.messages[static_cast<size_t>(i - 1)].authorId == msg.authorId);

            std::string bodyText = cleanDiscordTextForFont(msg.content, &snap.channels);
            if (bodyText.empty()) bodyText = msg.content;
            if (bodyText.size() > 600) bodyText = bodyText.substr(0, 597) + "...";

            const bool isQuote = (bodyText.rfind("> ", 0) == 0);
            const bool isCodeBlock = (bodyText.find("```") != std::string::npos);

            if (isQuote) {
                bodyText = trimCopy(bodyText.substr(2));
            } else if (isCodeBlock) {
                const size_t f1 = bodyText.find("```");
                const size_t f2 = bodyText.find("```", f1 + 3);
                if (f2 != std::string::npos && f2 > f1 + 3) {
                    bodyText = trimCopy(bodyText.substr(f1 + 3, f2 - (f1 + 3)));
                }
            }

            const int wrapW = isCodeBlock ? (msgTextW - 28) : (isQuote ? (msgTextW - 18) : msgTextW);
            const SDL_Color bodyCol = isCodeBlock ? pal.accentText : (isQuote ? kColMuted : kColBody);
            const bool hasText = !bodyText.empty();
            const CachedTextEntry* bodyEntry = hasText
                ? getOrCreateText(bodyText, fontRegular_, bodyCol, std::max(120, wrapW))
                : nullptr;
            const int bodyH = (bodyEntry && hasText) ? std::max(24, bodyEntry->h) : 0;
            const int bodyW = bodyEntry ? bodyEntry->w : 0;
            const int cardPadV = (hasText && isCodeBlock) ? 16 : 0;
            const int textBlockH = hasText ? (bodyH + cardPadV) : 0;

            struct AttLayout {
                const MessageAttachment* att = nullptr;
                std::string key;
                ChatImageCache::TextureView tex;
                int xOff = 0;
                int yOff = 0;
                int w = 0;
                int h = 0;
            };
            std::vector<AttLayout> imgLayouts;
            std::vector<AttLayout> fileLayouts;
            const size_t attCount = std::min(msg.attachments.size(), kMaxAttachmentsPerMessage);
            for (size_t ai = 0; ai < attCount; ++ai) {
                const auto& att = msg.attachments[ai];
                AttLayout lay;
                lay.att = &att;
                if (att.isImage) {
                    lay.key = chatImageCacheKey(att);
                    if (chatImages) {
                        lay.tex = chatImages->get(lay.key);
                    }
                    imgLayouts.push_back(std::move(lay));
                } else {
                    lay.w = std::min(msgTextW, 380);
                    lay.h = 30;
                    fileLayouts.push_back(std::move(lay));
                }
            }

            // Compact 2-column grid for 2..4 images so 4 portraits fit cleanly in 1080p viewport (IMG-3).
            int attachmentsH = 0;
            const bool useGrid = imgLayouts.size() >= 2;
            const int singleMaxW = std::max(180, std::min(460, msgTextW - 8));
            const int gridCellMaxW = std::max(120, std::min(226, (msgTextW - 18) / 2));
            const int maxCellW = useGrid ? gridCellMaxW : singleMaxW;
            const int maxCellH = useGrid ? 156 : 280;
            constexpr int kGridGap = 8;

            if (!imgLayouts.empty()) {
                int rowY = 0;
                for (size_t idx = 0; idx < imgLayouts.size(); ) {
                    const size_t cols = (useGrid && idx + 1 < imgLayouts.size()) ? 2u : 1u;
                    int rowMaxH = 0;
                    int xCur = 0;
                    for (size_t c = 0; c < cols; ++c) {
                        auto& lay = imgLayouts[idx + c];
                        if (lay.att->width > 0 && lay.att->height > 0) {
                            computeFittedImageSize(lay.att->width, lay.att->height, maxCellW, maxCellH, lay.w, lay.h);
                        } else if (lay.tex.texture && lay.tex.width > 0 && lay.tex.height > 0) {
                            computeFittedImageSize(lay.tex.width, lay.tex.height, maxCellW, maxCellH, lay.w, lay.h);
                        } else {
                            lay.w = std::min(maxCellW, useGrid ? 210 : 280);
                            lay.h = useGrid ? 132 : 150;
                        }
                        lay.xOff = xCur;
                        lay.yOff = rowY;
                        xCur += lay.w + kGridGap;
                        if (lay.h > rowMaxH) rowMaxH = lay.h;
                    }
                    rowY += rowMaxH + kGridGap;
                    idx += cols;
                }
                attachmentsH += rowY + 2;
            }
            for (auto& lay : fileLayouts) {
                lay.xOff = 0;
                lay.yOff = attachmentsH;
                attachmentsH += lay.h + 8;
            }

            const int gapBetweenTextAndAtt = (hasText && (!imgLayouts.empty() || !fileLayouts.empty())) ? 8 : 0;
            const int contentH = textBlockH + gapBetweenTextAndAtt + attachmentsH;
            const int rowH = grouped ? (contentH + 10) : (std::max(contentH, 24) + 44);
            my -= rowH;

            const int contentX = kChatX + 82;
            const int contentY = grouped ? (my + 2) : (my + 32);

            if (!grouped) {
                const int avCx = kChatX + 46;
                const int avCy = my + 24;
                SDL_Texture* avTex = (avatars && !msg.authorId.empty()) ? avatars->get(msg.authorId) : nullptr;
                if (avTex) {
                    SDL_Rect avDst { avCx - 20, avCy - 20, 40, 40 };
                    SDL_RenderCopy(renderer_, avTex, nullptr, &avDst);
                } else {
                    drawFilledCircle(avCx, avCy, 20, avatarColorForId(msg.authorId.empty() ? msg.authorName : msg.authorId));
                    std::string ini = msg.authorName.empty() ? "?" : msg.authorName.substr(0, 1);
                    ini[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(ini[0])));
                    drawText(ini, avCx - 6, avCy - 11, kColText, fontRegular_);
                }
                std::string cleanAuthor = cleanDiscordTextForFont(msg.authorName);
                if (cleanAuthor.empty()) cleanAuthor = msg.authorName;
                const bool isSelfAuthor = (!snap.selfUser.id.empty() && msg.authorId == snap.selfUser.id);
                drawText(cleanAuthor, contentX, my + 4, isSelfAuthor ? pal.accentText : kColText, fontRegular_, 420);
                int metaX = contentX + std::min(measureTextWidth(cleanAuthor, fontRegular_), 400) + 10;
                if (isSelfAuthor) {
                    drawBadge(metaX, my + 5, 48, 20, pal.accentSoft, pal.accent, "PS4", pal.accentText);
                    metaX += 58;
                }
                const std::string shortTs = formatShortTime(msg.timestamp);
                if (!shortTs.empty()) {
                    drawText(shortTs, metaX, my + 7, kColSubtle, fontSmall_);
                }
            }

            if (hasText) {
                if (isCodeBlock) {
                    const int boxW = std::min(msgTextW, std::max(260, bodyW + 30));
                    drawRoundedRect(contentX, contentY, boxW, bodyH + 16, 8, pal.rail);
                    drawRoundedOutline(contentX, contentY, boxW, bodyH + 16, 8, pal.divider);
                } else if (isQuote) {
                    drawRoundedRect(contentX, contentY, 4, bodyH + 2, 2, pal.accent);
                }

                if (bodyEntry && bodyEntry->tex) {
                    const int tx = isCodeBlock ? (contentX + 14) : (isQuote ? (contentX + 16) : contentX);
                    const int ty = isCodeBlock ? (contentY + 8) : contentY;
                    SDL_SetTextureAlphaMod(bodyEntry->tex, 255);
                    SDL_Rect dst { tx, ty, bodyEntry->w, bodyEntry->h };
                    SDL_RenderCopy(renderer_, bodyEntry->tex, nullptr, &dst);
                }
            }

            const int attBaseY = contentY + textBlockH + gapBetweenTextAndAtt;
            for (const auto& lay : imgLayouts) {
                const int ix = contentX + lay.xOff;
                const int iy = attBaseY + lay.yOff;
                drawRoundedRect(ix, iy, lay.w, lay.h, 8, pal.rail);
                if (lay.tex.texture) {
                    SDL_Rect imgDst { ix, iy, lay.w, lay.h };
                    SDL_RenderCopy(renderer_, lay.tex.texture, nullptr, &imgDst);
                } else if (lay.h >= 48 && lay.w >= 110) {
                    const bool failed = chatImages && chatImages->hasFailed(lay.key);
                    const std::string fname = lay.att->filename.empty()
                        ? std::string("image")
                        : truncateLabel(cleanDiscordTextForFont(lay.att->filename), useGrid ? 16 : 28);
                    drawText(fname, ix + 10, iy + lay.h / 2 - 18, kColMuted, fontSmall_, lay.w - 20);
                    drawText(failed ? tr(es, "Failed", "Error")
                                    : tr(es, "Loading...", "Cargando..."),
                             ix + 10, iy + lay.h / 2 + 2,
                             failed ? kColRed : kColSubtle, fontSmall_, lay.w - 20);
                }
                drawRoundedOutline(ix, iy, lay.w, lay.h, 8, pal.divider);
            }
            for (const auto& lay : fileLayouts) {
                const int fx = contentX + lay.xOff;
                const int fy = attBaseY + lay.yOff;
                const std::string fname = lay.att->filename.empty()
                    ? std::string(tr(es, "Attachment", "Adjunto"))
                    : truncateLabel(cleanDiscordTextForFont(lay.att->filename), 34);
                drawRoundedRect(fx, fy, lay.w, lay.h, 6, pal.rail);
                drawRoundedOutline(fx, fy, lay.w, lay.h, 6, pal.divider);
                drawText(std::string("[FILE] ") + fname, fx + 12, fy + 6, kColMuted, fontSmall_, lay.w - 24);
            }
            if (!grouped) {
                my -= 10;
            }
            if (my < chatTopY + 8) break;
        }

        if (my > chatTopY + 130 && !activeChanName.empty()) {
            std::string cleanBannerChan = cleanDiscordTextForFont(activeChanName);
            if (cleanBannerChan.empty()) cleanBannerChan = activeChanName;
            const int wy = std::max(chatTopY + 24, my - 126);
            drawFilledCircle(kChatX + 54, wy + 28, 28, pal.hover);
            if (activeIsDm) {
                drawText("@", kChatX + 43, wy + 13, kColText, fontTitle_);
            } else {
                drawHashIcon(kChatX + 45, wy + 19, kColText);
            }
            drawText(std::string(tr(es, "Welcome to ", "Bienvenido a ")) +
                         (activeIsDm ? "@" : "#") + cleanBannerChan + "!",
                     kChatX + 98, wy + 6, kColText, fontTitle_, kChatW - 140);
            drawText(activeIsDm
                         ? tr(es, "This is the beginning of your direct message history.",
                              "Este es el comienzo de tu historial de mensajes directos.")
                         : tr(es, "This is the start of the channel. Press [X] in Chat pane to send a message.",
                              "Este es el comienzo del canal. Pulsa [X] en Chat para escribir un mensaje."),
                     kChatX + 98, wy + 40, kColMuted, fontSmall_, kChatW - 140);
            drawRect(kChatX + 26, wy + 80, kChatW - 52, 1, pal.divider);
        }
        SDL_RenderSetClipRect(renderer_, nullptr);
    } else {
        drawText(activeChanName.empty()
                     ? tr(es, "Pick Direct Messages (top icon) or a server on the left with D-Pad + [X].",
                          "Elige Mensajes Directos (icono superior) o un servidor a la izquierda con D-Pad + [X].")
                     : tr(es, "No messages yet. Press [X] in Chat pane to send the first message!",
                          "Aun no hay mensajes. Pulsa [X] en el panel de Chat para enviar el primero!"),
                 kChatX + 34, chatTopY + 32, kColMuted, fontRegular_, kChatW - 68);
    }

    // --------------------------------------------------------------------------
    // Column 4: Members / In Voice Activity Panel
    // --------------------------------------------------------------------------
    if (showMembers) {
        renderMembersPanel(state, avatars, kChatX + kChatW, kMembersW, kTopBarH, kBodyBottom);
    }

    // Floating Server Name Tooltip
    if (state.activePane == UiPane::Guilds && !hoveredServerTooltip.empty() && !hasOverlay) {
        const std::string tip = truncateLabel(hoveredServerTooltip, 28);
        const int tipW = std::min(340, measureTextWidth(tip, fontSmall_) + 28);
        const int tipY = std::max(10, std::min(kBodyBottom - 44, hoveredTooltipY));
        drawRoundedRect(kRailW + 8, tipY, tipW, 34, 8, pal.rail);
        drawRoundedOutline(kRailW + 8, tipY, tipW, 34, 8, pal.accent);
        drawText(tip, kRailW + 22, tipY + 8, kColText, fontSmall_);
    }

    // Discord Rounded Message Input Box with sleek '+' circle
    drawRoundedRect(kChatX + 24, inputBarY, kChatW - 48, 52, 12, pal.input);
    if (state.activePane == UiPane::Messages) {
        drawRoundedOutline(kChatX + 24, inputBarY, kChatW - 48, 52, 12, pal.accent);
    }
    drawFilledCircle(kChatX + 52, inputBarY + 26, 14, pal.hover);
    drawRect(kChatX + 46, inputBarY + 25, 13, 2, kColMuted);
    drawRect(kChatX + 51, inputBarY + 20, 2, 13, kColMuted);

    const std::string inputHint = activeChanName.empty()
        ? tr(es, "Select a text channel or DM, then press [X] to type",
             "Elige un canal de texto o DM y pulsa [X] para escribir")
        : (std::string(tr(es, "Message ", "Enviar mensaje a ")) +
           (activeIsDm ? "@" : "#") + activeChanName +
           tr(es, "   —   Press [X] to open PS4 keyboard", "   —   Pulsa [X] para abrir teclado PS4"));
    drawText(inputHint, kChatX + 80, inputBarY + 15,
             state.activePane == UiPane::Messages ? kColBody : kColSubtle, fontRegular_, kChatW - 118);

    if (!state.bannerError.empty()) {
        drawRoundedRect(kChatX + 24, chatTopY + 4, kChatW - 48, 42, 10, kColRedSoft);
        drawRoundedOutline(kChatX + 24, chatTopY + 4, kChatW - 48, 42, 10, kColRed);
        drawText(state.bannerError, kChatX + 40, chatTopY + 14, kColText, fontSmall_, kChatW - 80);
    }

    // Slim Bottom DualShock 4 Legend Bar
    drawRect(0, kBodyBottom, kWidth, kFooterH, pal.rail);
    drawRect(0, kBodyBottom, kWidth, 1, pal.hairline);
    drawText(tr(es,
                "[L1/R1] Pane  |  [X] Select/Type  |  [Tri] Mute  |  [Sq] Streams  |  [R2] Go Live  |  [L2] Stage  |  [L3] Settings  |  [R3] Login  |  [Circ] Back  |  [OPT] Logs",
                "[L1/R1] Panel  |  [X] Elegir/Escr  |  [Tri] Mute  |  [Cuad] Streams  |  [R2] Go Live  |  [L2] Stage  |  [L3] Ajustes  |  [R3] Sesion  |  [Circ] Salir  |  [OPT] Logs"),
             24, kBodyBottom + 10, kColSubtle, fontSmall_, kWidth - 48);

    animInitialized_ = true;
    renderOverlays(state);
    SDL_RenderPresent(renderer_);
}

}  // namespace pscordia
