#include "pscordia/discord/rest_client.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/discord/curl_tls.hpp"

#include <algorithm>
#include <cstdlib>
#include <curl/curl.h>
#include <mutex>
#include <nlohmann/json.hpp>

namespace pscordia {

namespace {

std::once_flag gCurlInitOnce;

size_t writeCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

}  // namespace

RestClient::RestClient(const AppConfig& config)
    : config_(config), auth_(config) {
    std::call_once(gCurlInitOnce, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

RestClient::~RestClient() = default;

void RestClient::updateConfig(const AppConfig& config) {
    std::lock_guard<std::mutex> lk(cfgMutex_);
    config_ = config;
    auth_ = AuthProfile(config);
}

bool RestClient::request(const std::string& method,
                         const std::string& endpointPath,
                         const std::string& jsonBody,
                         std::string& outResponseBody,
                         long& outHttpCode,
                         std::string& outError) {
    outResponseBody.clear();
    outHttpCode = 0;

    AppConfig cfgSnap;
    std::vector<std::string> headersSnap;
    {
        std::lock_guard<std::mutex> lk(cfgMutex_);
        cfgSnap = config_;
        headersSnap = auth_.buildRestHeaders();
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        outError = "curl_easy_init failed";
        return false;
    }

    const std::string url = cfgSnap.restBaseUrl + endpointPath;
    if (cfgSnap.verifyTls && url.rfind("https://", 0) != 0) {
        outError = "Refusing non-HTTPS REST URL when TLS verification is enabled";
        curl_easy_cleanup(curl);
        return false;
    }
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &outResponseBody);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (!cfgSnap.proxyUrl.empty()) {
        curl_easy_setopt(curl, CURLOPT_PROXY, cfgSnap.proxyUrl.c_str());
    }

    const std::string caBundle = resolveCaBundlePath();
    std::string tlsErr;
    if (!configureCurlTls(curl, cfgSnap.verifyTls, caBundle, tlsErr, true)) {
        outError = tlsErr;
        curl_easy_cleanup(curl);
        return false;
    }

    const bool isGet = (method == "GET");
    struct curl_slist* headerList = nullptr;
    for (const auto& h : headersSnap) {
        if (isGet && (h.rfind("Content-Type:", 0) == 0 || h.rfind("Origin:", 0) == 0)) {
            continue;
        }
        headerList = curl_slist_append(headerList, h.c_str());
    }
    if (cfgSnap.accountType == AccountType::User) {
        headerList = curl_slist_append(headerList, "Accept-Language: en-US,en;q=0.9");
        headerList = curl_slist_append(headerList, "Sec-Fetch-Dest: empty");
        headerList = curl_slist_append(headerList, "Sec-Fetch-Mode: cors");
        headerList = curl_slist_append(headerList, "Sec-Fetch-Site: same-origin");
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);

    if (method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, jsonBody.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(jsonBody.size()));
    } else if (method != "GET") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
        if (!jsonBody.empty()) {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, jsonBody.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(jsonBody.size()));
        }
    }

    const CURLcode rc = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &outHttpCode);

    curl_slist_free_all(headerList);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        outError = std::string("CURL error: ") + curl_easy_strerror(rc);
        return false;
    }

    if (outHttpCode < 200 || outHttpCode >= 300) {
        outError = "HTTP " + std::to_string(outHttpCode) + " en " + endpointPath;
        if (outHttpCode == 401) {
            PSC_LOG_WARN("REST", outError + " (acct=" +
                         std::string(config_.accountType == AccountType::Bot ? "bot" : "user") +
                         " tok_len=" + std::to_string(config_.token.size()) + ") -> " +
                         outResponseBody.substr(0, 160));
        } else {
            PSC_LOG_WARN("REST", outError + " -> " + outResponseBody.substr(0, 160));
        }
        return false;
    }

    return true;
}

bool RestClient::getCurrentUser(UserSelf& outUser, std::string& outError) {
    std::string body;
    long code = 0;
    if (!request("GET", "/users/@me", "", body, code, outError)) {
        return false;
    }

    try {
        auto j = nlohmann::json::parse(body);
        outUser.id = j.value("id", "");
        outUser.username = j.value("username", "");
        if (j.contains("global_name") && j["global_name"].is_string()) {
            outUser.globalName = j["global_name"].get<std::string>();
        }
        outUser.discriminator = j.value("discriminator", "0");
        if (j.contains("avatar") && j["avatar"].is_string()) {
            outUser.avatar = j["avatar"].get<std::string>();
        }
        return !outUser.id.empty();
    } catch (const std::exception& ex) {
        outError = std::string("JSON parse @me: ") + ex.what();
        return false;
    }
}

bool RestClient::getGuilds(std::vector<Guild>& outGuilds, std::string& outError) {
    std::string body;
    long code = 0;
    if (!request("GET", "/users/@me/guilds", "", body, code, outError)) {
        return false;
    }

    try {
        auto arr = nlohmann::json::parse(body);
        if (!arr.is_array()) {
            outError = "Respuesta inesperada en /users/@me/guilds";
            return false;
        }
        outGuilds.clear();
        for (const auto& item : arr) {
            Guild g;
            g.id = item.value("id", "");
            g.name = item.value("name", "Servidor");
            if (!g.id.empty()) {
                outGuilds.push_back(std::move(g));
            }
        }
        return true;
    } catch (const std::exception& ex) {
        outError = std::string("JSON parse guilds: ") + ex.what();
        return false;
    }
}

bool RestClient::getDmChannels(std::vector<Channel>& outChannels, std::string& outError) {
    std::string body;
    long code = 0;
    if (!request("GET", "/users/@me/channels", "", body, code, outError)) {
        return false;
    }

    try {
        auto arr = nlohmann::json::parse(body);
        if (!arr.is_array()) {
            outError = "Respuesta inesperada en /users/@me/channels";
            return false;
        }
        struct DmEntry {
            Channel ch;
            uint64_t sortKey = 0;
        };
        std::vector<DmEntry> entries;
        for (const auto& item : arr) {
            if (!item.is_object()) continue;
            Channel c;
            c.id = item.value("id", "");
            c.guildId = "@me";
            c.type = static_cast<ChannelType>(item.value("type", 1));
            if (item.contains("name") && item["name"].is_string() && !item["name"].get<std::string>().empty()) {
                c.name = item["name"].get<std::string>();
            } else if (item.contains("recipients") && item["recipients"].is_array()) {
                std::string joined;
                for (const auto& r : item["recipients"]) {
                    if (!r.is_object()) continue;
                    std::string rname;
                    if (r.contains("global_name") && r["global_name"].is_string() && !r["global_name"].get<std::string>().empty()) {
                        rname = r["global_name"].get<std::string>();
                    } else {
                        rname = r.value("username", "");
                    }
                    if (!rname.empty()) {
                        if (!joined.empty()) joined += ", ";
                        joined += rname;
                    }
                }
                c.name = joined;
            }
            if (c.name.empty()) {
                c.name = (c.type == ChannelType::GroupDM) ? "Group DM" : "DM";
            }
            if (!c.id.empty() && c.isTextLike()) {
                uint64_t sortKey = 0;
                if (item.contains("last_message_id") && item["last_message_id"].is_string()) {
                    const std::string& lmid = item["last_message_id"].get_ref<const std::string&>();
                    sortKey = std::strtoull(lmid.c_str(), nullptr, 10);
                }
                if (sortKey == 0) {
                    sortKey = std::strtoull(c.id.c_str(), nullptr, 10);
                }
                entries.push_back(DmEntry{std::move(c), sortKey});
            }
        }
        std::sort(entries.begin(), entries.end(), [](const DmEntry& a, const DmEntry& b) {
            return a.sortKey > b.sortKey;
        });
        outChannels.clear();
        outChannels.reserve(entries.size());
        int idx = 0;
        for (auto& e : entries) {
            e.ch.position = idx++;
            outChannels.push_back(std::move(e.ch));
        }
        return true;
    } catch (const std::exception& ex) {
        outError = std::string("JSON parse DMs: ") + ex.what();
        return false;
    }
}

bool RestClient::getGuildChannels(const std::string& guildId,
                                  std::vector<Channel>& outChannels,
                                  std::string& outError) {
    std::string body;
    long code = 0;
    if (!request("GET", "/guilds/" + guildId + "/channels", "", body, code, outError)) {
        return false;
    }

    try {
        auto arr = nlohmann::json::parse(body);
        if (!arr.is_array()) {
            outError = "Respuesta inesperada en channels";
            return false;
        }
        outChannels.clear();
        for (const auto& item : arr) {
            Channel c;
            c.id = item.value("id", "");
            c.guildId = guildId;
            c.name = item.value("name", "canal");
            c.type = static_cast<ChannelType>(item.value("type", -1));
            c.position = item.value("position", 0);
            if (!c.id.empty() && (c.isTextLike() || c.isVoiceLike()) && c.name != "__hidden__") {
                outChannels.push_back(std::move(c));
            }
        }
        std::sort(outChannels.begin(), outChannels.end(), [](const Channel& a, const Channel& b) {
            if (a.isTextLike() != b.isTextLike()) {
                return a.isTextLike();
            }
            return a.position < b.position;
        });
        return true;
    } catch (const std::exception& ex) {
        outError = std::string("JSON parse channels: ") + ex.what();
        return false;
    }
}

bool RestClient::getChannelMessages(const std::string& channelId,
                                    int limit,
                                    std::vector<Message>& outMessages,
                                    std::string& outError) {
    std::string body;
    long code = 0;
    const std::string path = "/channels/" + channelId + "/messages?limit=" + std::to_string(limit);
    if (!request("GET", path, "", body, code, outError)) {
        return false;
    }

    try {
        auto arr = nlohmann::json::parse(body);
        if (!arr.is_array()) {
            outError = "Respuesta inesperada en messages";
            return false;
        }
        outMessages.clear();
        for (const auto& item : arr) {
            Message m;
            m.id = item.value("id", "");
            m.channelId = item.value("channel_id", channelId);
            m.content = item.value("content", "");
            m.timestamp = item.value("timestamp", "");
            if (item.contains("author") && item["author"].is_object()) {
                const auto& a = item["author"];
                m.authorId = a.value("id", "");
                if (a.contains("global_name") && a["global_name"].is_string() && !a["global_name"].get<std::string>().empty()) {
                    m.authorName = a["global_name"].get<std::string>();
                } else {
                    m.authorName = a.value("username", "Usuario");
                }
                if (a.contains("avatar") && a["avatar"].is_string()) {
                    m.authorAvatar = a["avatar"].get<std::string>();
                }
            }
            m.attachments = extractDiscordAttachments(item, m.id);
            outMessages.push_back(std::move(m));
        }
        std::reverse(outMessages.begin(), outMessages.end());
        return true;
    } catch (const std::exception& ex) {
        outError = std::string("JSON parse messages: ") + ex.what();
        return false;
    }
}

bool RestClient::getChannelMessagesAfter(const std::string& channelId,
                                          const std::string& afterMessageId,
                                          int limit,
                                          std::vector<Message>& outMessages,
                                          std::string& outError) {
    if (afterMessageId.empty()) {
        return getChannelMessages(channelId, limit, outMessages, outError);
    }
    std::string body;
    long code = 0;
    const std::string path = "/channels/" + channelId + "/messages?after=" + afterMessageId +
                             "&limit=" + std::to_string(limit);
    if (!request("GET", path, "", body, code, outError)) {
        return false;
    }

    try {
        auto arr = nlohmann::json::parse(body);
        if (!arr.is_array()) {
            outError = "Respuesta inesperada en messages?after";
            return false;
        }
        outMessages.clear();
        for (const auto& item : arr) {
            Message m;
            m.id = item.value("id", "");
            m.channelId = item.value("channel_id", channelId);
            m.content = item.value("content", "");
            m.timestamp = item.value("timestamp", "");
            if (item.contains("author") && item["author"].is_object()) {
                const auto& a = item["author"];
                m.authorId = a.value("id", "");
                if (a.contains("global_name") && a["global_name"].is_string() && !a["global_name"].get<std::string>().empty()) {
                    m.authorName = a["global_name"].get<std::string>();
                } else {
                    m.authorName = a.value("username", "Usuario");
                }
                if (a.contains("avatar") && a["avatar"].is_string()) {
                    m.authorAvatar = a["avatar"].get<std::string>();
                }
            }
            m.attachments = extractDiscordAttachments(item, m.id);
            outMessages.push_back(std::move(m));
        }
        std::reverse(outMessages.begin(), outMessages.end());
        return true;
    } catch (const std::exception& ex) {
        outError = std::string("JSON parse messages?after: ") + ex.what();
        return false;
    }
}

bool RestClient::sendMessage(const std::string& channelId,
                             const std::string& content,
                             std::string& outError,
                             Message* outSentMessage) {
    if (content.empty()) {
        return true;
    }
    nlohmann::json payload{{"content", content}};
    std::string body;
    long code = 0;
    if (!request("POST", "/channels/" + channelId + "/messages", payload.dump(), body, code, outError)) {
        return false;
    }
    if (outSentMessage && !body.empty()) {
        try {
            const auto item = nlohmann::json::parse(body);
            if (item.is_object()) {
                outSentMessage->id = item.value("id", "");
                outSentMessage->channelId = item.value("channel_id", channelId);
                outSentMessage->content = item.value("content", content);
                outSentMessage->timestamp = item.value("timestamp", "");
                if (item.contains("author") && item["author"].is_object()) {
                    const auto& a = item["author"];
                    outSentMessage->authorId = a.value("id", "");
                    if (a.contains("global_name") && a["global_name"].is_string() && !a["global_name"].get<std::string>().empty()) {
                        outSentMessage->authorName = a["global_name"].get<std::string>();
                    } else {
                        outSentMessage->authorName = a.value("username", "Usuario");
                    }
                    if (a.contains("avatar") && a["avatar"].is_string()) {
                        outSentMessage->authorAvatar = a["avatar"].get<std::string>();
                    }
                }
                outSentMessage->attachments = extractDiscordAttachments(item, outSentMessage->id);
            }
        } catch (...) {
        }
    }
    return true;
}

bool RestClient::ringDmCall(const std::string& channelId, std::string& outError) {
    if (channelId.empty()) {
        return false;
    }
    std::string body;
    long code = 0;
    return request("POST", "/channels/" + channelId + "/call/ring", "{\"recipients\":null}", body, code, outError);
}

}  // namespace pscordia
