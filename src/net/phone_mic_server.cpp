#include "pscordia/net/phone_mic_server.hpp"

#include "pscordia/core/config.hpp"
#include "pscordia/core/logger.hpp"
#include "pscordia/discord/auth_profile.hpp"
#include "pscordia/platform/ps4_audio.hpp"
#include "pscordia/platform/ps4_random.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha1.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

// Runtime certificate generation needs mbedTLS's write features. They are enabled in a
// default mbedTLS build but may be compiled out of a size-optimized port. If so, the
// generation path degrades to a stub and the server disables itself cleanly (the daemon
// is never affected).
#if defined(MBEDTLS_X509_CRT_WRITE_C) && defined(MBEDTLS_PK_WRITE_C) && \
    defined(MBEDTLS_PEM_WRITE_C) && defined(MBEDTLS_RSA_C) && defined(MBEDTLS_GENPRIME)
#define PSCORDIA_PHONE_MIC_CAN_GEN_CERT 1
#include <mbedtls/rsa.h>
#else
#define PSCORDIA_PHONE_MIC_CAN_GEN_CERT 0
#endif

namespace pscordia {

namespace {

constexpr const char* kCertCachePath = "/data/pscordia/phone_mic_cert.pem";
constexpr const char* kKeyCachePath = "/data/pscordia/phone_mic_key.pem";
// The IP the cached cert's SAN was built for; regenerate if the LAN IP changes.
constexpr const char* kCertIpPath = "/data/pscordia/phone_mic_cert_ip.txt";

// Self-contained mic page. Captures the phone mic, resamples to 48 kHz mono PCM16, and
// streams it over a same-origin WebSocket. No external resources.
constexpr const char* kMicPageHtml = R"HTMLPAGE(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1">
<title>PSCordia Phone Mic</title>
<style>
  :root { color-scheme: dark; }
  body { margin:0; font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;
         background:#1a1b1e; color:#e8e8ea; display:flex; min-height:100vh; align-items:center;
         justify-content:center; text-align:center; -webkit-tap-highlight-color:transparent; }
  .card { width:88%; max-width:420px; }
  h1 { font-size:1.4rem; margin:0 0 .25rem; }
  p.sub { color:#9aa0a6; margin:0 0 1.6rem; font-size:.95rem; }
  button { appearance:none; border:0; border-radius:16px; padding:22px 28px; font-size:1.25rem;
           font-weight:600; width:100%; color:#fff; background:#5865f2; transition:background .15s; }
  button:active { background:#4752c4; }
  button.live { background:#d83c3e; }
  #status { margin-top:1.4rem; font-size:1rem; color:#9aa0a6; min-height:1.4em; }
  .dot { display:inline-block; width:10px; height:10px; border-radius:50%; background:#4f545c;
         margin-right:8px; vertical-align:middle; }
  .dot.on { background:#3ba55d; }
  .meter { margin-top:1rem; height:8px; border-radius:4px; background:#2b2d31; overflow:hidden; }
  .meter > i { display:block; height:100%; width:0%; background:#3ba55d; transition:width .08s; }
</style>
</head>
<body>
<div class="card">
  <h1>PSCordia Phone Mic</h1>
  <p class="sub">Talk through this phone while your PS4 streams.</p>
  <button id="btn">Start talking</button>
  <div id="status"><span class="dot" id="dot"></span><span id="msg">Idle</span></div>
  <div class="meter"><i id="level"></i></div>
</div>
<script>
(function(){
  var btn=document.getElementById('btn'), msg=document.getElementById('msg'),
      dot=document.getElementById('dot'), level=document.getElementById('level');
  var ws=null, ctx=null, srcNode=null, proc=null, muteNode=null, stream=null, live=false;
  function setMsg(t,on){ msg.textContent=t; dot.className='dot'+(on?' on':''); }
  function wsUrl(){ return (location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws'; }

  function stopAll(){
    live=false; btn.textContent='Start talking'; btn.className=''; level.style.width='0%';
    try{ if(proc){ proc.disconnect(); proc.onaudioprocess=null; } }catch(e){}
    try{ if(srcNode) srcNode.disconnect(); }catch(e){}
    try{ if(muteNode) muteNode.disconnect(); }catch(e){}
    try{ if(ctx) ctx.close(); }catch(e){}
    try{ if(stream) stream.getTracks().forEach(function(t){t.stop();}); }catch(e){}
    try{ if(ws && ws.readyState<=1) ws.close(); }catch(e){}
    ws=null; ctx=null; srcNode=null; proc=null; muteNode=null; stream=null;
  }

  function start(){
    setMsg('Requesting microphone...',false);
    navigator.mediaDevices.getUserMedia({audio:{echoCancellation:true,noiseSuppression:true,autoGainControl:true},video:false})
    .then(function(s){
      stream=s;
      var AC=window.AudioContext||window.webkitAudioContext;
      ctx=new AC();
      if(ctx.resume) ctx.resume();
      ws=new WebSocket(wsUrl());
      ws.binaryType='arraybuffer';
      ws.onopen=function(){
        live=true; btn.textContent='Stop'; btn.className='live'; setMsg('Connected - talking',true);
        srcNode=ctx.createMediaStreamSource(stream);
        proc=ctx.createScriptProcessor(4096,1,1);
        var inRate=ctx.sampleRate, outRate=48000;
        proc.onaudioprocess=function(e){
          if(!ws||ws.readyState!==1) return;
          var input=e.inputBuffer.getChannelData(0), out;
          if(inRate===outRate){ out=input; }
          else {
            var ratio=outRate/inRate, n=Math.max(1,Math.floor(input.length*ratio));
            out=new Float32Array(n);
            for(var i=0;i<n;i++){ var pos=i/ratio, i0=Math.floor(pos),
              i1=Math.min(i0+1,input.length-1), f=pos-i0;
              out[i]=input[i0]*(1-f)+input[i1]*f; }
          }
          var pcm=new Int16Array(out.length), peak=0;
          for(var j=0;j<out.length;j++){ var v=out[j]; if(v>1)v=1; else if(v<-1)v=-1;
            if(v>peak)peak=v; pcm[j]=v<0?v*0x8000:v*0x7FFF; }
          try{ ws.send(pcm.buffer); }catch(err){}
          level.style.width=Math.min(100,Math.round(peak*140))+'%';
        };
        muteNode=ctx.createGain(); muteNode.gain.value=0;
        srcNode.connect(proc); proc.connect(muteNode); muteNode.connect(ctx.destination);
      };
      ws.onclose=function(){ if(live) setMsg('Disconnected',false); stopAll(); };
      ws.onerror=function(){ setMsg('Connection error',false); };
    })
    .catch(function(err){ setMsg('Mic blocked: '+(err&&err.name?err.name:err),false); stopAll(); });
  }

  btn.onclick=function(){ if(live){ stopAll(); setMsg('Idle',false); } else { start(); } };
})();
</script>
</body>
</html>)HTMLPAGE";

std::string readFileToString(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        return {};
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void writeStringToFile(const char* path, const std::string& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (f.is_open()) {
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
    }
}

// Best-effort discovery of the console's LAN IPv4 so we can print a reachable URL.
std::string discoverLocalIp() {
    int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        return {};
    }
    sockaddr_in remote {};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &remote.sin_addr);
    std::string ip;
    if (::connect(s, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == 0) {
        sockaddr_in local {};
        socklen_t len = sizeof(local);
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            char buf[INET_ADDRSTRLEN] {};
            if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf))) {
                ip = buf;
            }
        }
    }
    ::close(s);
    return ip;
}

std::string wsAcceptKey(const std::string& clientKey) {
    static constexpr const char* kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    const std::string concat = clientKey + kGuid;
    unsigned char hash[20] {};
#if MBEDTLS_VERSION_MAJOR >= 3
    mbedtls_sha1(reinterpret_cast<const unsigned char*>(concat.data()), concat.size(), hash);
#else
    mbedtls_sha1_ret(reinterpret_cast<const unsigned char*>(concat.data()), concat.size(), hash);
#endif
    return AuthProfile::base64Encode(std::string(reinterpret_cast<const char*>(hash), sizeof(hash)));
}

std::string headerValue(const std::string& headers, const std::string& nameLower) {
    // headers is the raw request block; do a case-insensitive line scan.
    std::istringstream ss(headers);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, colon);
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (key == nameLower) {
            std::string val = line.substr(colon + 1);
            size_t a = val.find_first_not_of(" \t");
            size_t b = val.find_last_not_of(" \t");
            if (a == std::string::npos) {
                return {};
            }
            return val.substr(a, b - a + 1);
        }
    }
    return {};
}

}  // namespace

struct PhoneMicServer::Impl {
    mbedtls_net_context listenCtx;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt srvcert;
    mbedtls_pk_context pkey;
    mbedtls_ctr_drbg_context ctrDrbg;
    mbedtls_entropy_context entropy;
    bool structsInit = false;

    void initStructs() {
        mbedtls_net_init(&listenCtx);
        mbedtls_ssl_config_init(&conf);
        mbedtls_x509_crt_init(&srvcert);
        mbedtls_pk_init(&pkey);
        mbedtls_ctr_drbg_init(&ctrDrbg);
        mbedtls_entropy_init(&entropy);
        mbedtls_entropy_add_source(&entropy, &mbedtlsPs4EntropySource, nullptr, 32,
                                   MBEDTLS_ENTROPY_SOURCE_STRONG);
        structsInit = true;
    }

    void freeStructs() {
        if (!structsInit) {
            return;
        }
        mbedtls_net_free(&listenCtx);
        mbedtls_ssl_config_free(&conf);
        mbedtls_x509_crt_free(&srvcert);
        mbedtls_pk_free(&pkey);
        mbedtls_ctr_drbg_free(&ctrDrbg);
        mbedtls_entropy_free(&entropy);
        structsInit = false;
    }

    // Parse a cert+key PEM pair into srvcert/pkey.
    bool parsePem(const std::string& certPem, const std::string& keyPem) {
        if (certPem.empty() || keyPem.empty()) {
            return false;
        }
        if (mbedtls_x509_crt_parse(&srvcert,
                                   reinterpret_cast<const unsigned char*>(certPem.c_str()),
                                   certPem.size() + 1) != 0) {
            return false;
        }
#if MBEDTLS_VERSION_MAJOR >= 3
        if (mbedtls_pk_parse_key(&pkey,
                                 reinterpret_cast<const unsigned char*>(keyPem.c_str()),
                                 keyPem.size() + 1, nullptr, 0,
                                 mbedtls_ctr_drbg_random, &ctrDrbg) != 0) {
            return false;
        }
#else
        if (mbedtls_pk_parse_key(&pkey,
                                 reinterpret_cast<const unsigned char*>(keyPem.c_str()),
                                 keyPem.size() + 1, nullptr, 0) != 0) {
            return false;
        }
#endif
        return true;
    }

    // Generate a fresh self-signed RSA-2048 cert + key, writing the PEMs to out params.
    // ip4/hasIp supply the LAN IPv4 (4 octets) placed in the Subject Alternative Name.
    bool generatePem(std::string& outCertPem, std::string& outKeyPem,
                     const unsigned char* ip4, bool hasIp) {
#if PSCORDIA_PHONE_MIC_CAN_GEN_CERT
        mbedtls_pk_context key;
        mbedtls_pk_init(&key);
        bool ok = false;
        do {
            if (mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) != 0) {
                break;
            }
            if (mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &ctrDrbg,
                                    2048, 65537) != 0) {
                break;
            }
            unsigned char keyBuf[4096] {};
            if (mbedtls_pk_write_key_pem(&key, keyBuf, sizeof(keyBuf)) != 0) {
                break;
            }
            outKeyPem.assign(reinterpret_cast<char*>(keyBuf));

            mbedtls_x509write_cert crt;
            mbedtls_x509write_crt_init(&crt);
            bool crtOk = false;
            do {
                mbedtls_x509write_crt_set_subject_key(&crt, &key);
                mbedtls_x509write_crt_set_issuer_key(&crt, &key);
                if (mbedtls_x509write_crt_set_subject_name(&crt, "CN=PSCordia Phone Mic") != 0) {
                    break;
                }
                if (mbedtls_x509write_crt_set_issuer_name(&crt, "CN=PSCordia Phone Mic") != 0) {
                    break;
                }
                mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
                mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
#if MBEDTLS_VERSION_MAJOR >= 3
                unsigned char serial[] = {0x01};
                if (mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial)) != 0) {
                    break;
                }
#else
                mbedtls_mpi serial;
                mbedtls_mpi_init(&serial);
                mbedtls_mpi_lset(&serial, 1);
                const int serRc = mbedtls_x509write_crt_set_serial(&crt, &serial);
                mbedtls_mpi_free(&serial);
                if (serRc != 0) {
                    break;
                }
#endif
                // iOS/Safari reject non-compliant certs with a HARD error that offers no
                // "visit anyway" link. Make the cert Apple-compliant: validity <= 398 days,
                // a Subject Alternative Name carrying the LAN IP, serverAuth EKU, plus key
                // usage and basic constraints. It is still self-signed, so Safari shows a
                // "Not Private" warning WITH a working "visit this website" override.
                if (mbedtls_x509write_crt_set_validity(&crt, "20261201000000",
                                                       "20271215000000") != 0) {
                    break;
                }
                mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
                mbedtls_x509write_crt_set_key_usage(
                    &crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_KEY_ENCIPHERMENT);
                // Extended Key Usage = id-kp-serverAuth (1.3.6.1.5.5.7.3.1), DER-encoded.
                {
                    static const unsigned char kEkuServerAuth[] = {
                        0x30, 0x0A, 0x06, 0x08, 0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};
                    mbedtls_x509write_crt_set_extension(
                        &crt, MBEDTLS_OID_EXTENDED_KEY_USAGE,
                        MBEDTLS_OID_SIZE(MBEDTLS_OID_EXTENDED_KEY_USAGE), 0, kEkuServerAuth,
                        sizeof(kEkuServerAuth));
                }
                // Subject Alternative Name = iPAddress: GeneralNames SEQUENCE holding one
                // [7] IMPLICIT OCTET STRING of 4 bytes. Required by iOS for a usable cert.
                if (hasIp && ip4) {
                    const unsigned char san[8] = {0x30, 0x06, 0x87, 0x04,
                                                  ip4[0], ip4[1], ip4[2], ip4[3]};
                    mbedtls_x509write_crt_set_extension(
                        &crt, MBEDTLS_OID_SUBJECT_ALT_NAME,
                        MBEDTLS_OID_SIZE(MBEDTLS_OID_SUBJECT_ALT_NAME), 0, san, sizeof(san));
                }
                unsigned char crtBuf[4096] {};
                if (mbedtls_x509write_crt_pem(&crt, crtBuf, sizeof(crtBuf),
                                              mbedtls_ctr_drbg_random, &ctrDrbg) != 0) {
                    break;
                }
                outCertPem.assign(reinterpret_cast<char*>(crtBuf));
                crtOk = true;
            } while (false);
            mbedtls_x509write_crt_free(&crt);
            ok = crtOk && !outCertPem.empty() && !outKeyPem.empty();
        } while (false);
        mbedtls_pk_free(&key);
        return ok;
#else
        (void)outCertPem;
        (void)outKeyPem;
        (void)ip4;
        (void)hasIp;
        return false;
#endif
    }
};

PhoneMicServer::PhoneMicServer() : impl_(std::make_unique<Impl>()) {}

PhoneMicServer::~PhoneMicServer() {
    stop();
}

bool PhoneMicServer::start(Ps4Audio& audio, uint16_t port) {
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }
    audio_ = &audio;
    port_ = port;

    impl_->initStructs();

    const char* pers = "pscordia_phone_mic";
    if (mbedtls_ctr_drbg_seed(&impl_->ctrDrbg, mbedtls_entropy_func, &impl_->entropy,
                              reinterpret_cast<const unsigned char*>(pers),
                              std::strlen(pers)) != 0) {
        PSC_LOG_ERROR("PHONEMIC", "ctr_drbg_seed failed; phone mic disabled");
        impl_->freeStructs();
        return false;
    }

    // Discover our LAN IPv4 first: iOS requires it inside the cert's SAN, so the cert is
    // bound to the current IP. Parse it to 4 octets for the SAN extension.
    const std::string ip = discoverLocalIp();
    unsigned char ip4[4] = {0, 0, 0, 0};
    bool hasIp = false;
    if (!ip.empty()) {
        in_addr parsed {};
        if (inet_pton(AF_INET, ip.c_str(), &parsed) == 1) {
            std::memcpy(ip4, &parsed.s_addr, sizeof(ip4));
            hasIp = true;
        }
    }

    // Reuse the cached cert only if it was generated for the current IP; otherwise (or if
    // no cache / an older incompatible cert exists) regenerate and overwrite it.
    const std::string cachedIp = readFileToString(kCertIpPath);
    bool haveCert = false;
    if (hasIp && !cachedIp.empty() && cachedIp == ip) {
        haveCert = impl_->parsePem(readFileToString(kCertCachePath),
                                   readFileToString(kKeyCachePath));
    }
    if (!haveCert) {
        // Reset any partial parse before regenerating.
        mbedtls_x509_crt_free(&impl_->srvcert);
        mbedtls_pk_free(&impl_->pkey);
        mbedtls_x509_crt_init(&impl_->srvcert);
        mbedtls_pk_init(&impl_->pkey);

        std::string certPem;
        std::string keyPem;
        if (impl_->generatePem(certPem, keyPem, ip4, hasIp) &&
            impl_->parsePem(certPem, keyPem)) {
            writeStringToFile(kCertCachePath, certPem);
            writeStringToFile(kKeyCachePath, keyPem);
            writeStringToFile(kCertIpPath, ip);
            haveCert = true;
            PSC_LOG_INFO("PHONEMIC",
                         std::string("Generated self-signed certificate for phone mic (ip=") +
                             (ip.empty() ? std::string("unknown") : ip) + ")");
        }
    }
    if (!haveCert) {
        PSC_LOG_ERROR("PHONEMIC",
                      "No TLS certificate available (mbedTLS cert-write unsupported?); phone mic disabled");
        impl_->freeStructs();
        return false;
    }

    if (mbedtls_ssl_config_defaults(&impl_->conf, MBEDTLS_SSL_IS_SERVER,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        PSC_LOG_ERROR("PHONEMIC", "ssl_config_defaults failed; phone mic disabled");
        impl_->freeStructs();
        return false;
    }
    mbedtls_ssl_conf_rng(&impl_->conf, mbedtls_ctr_drbg_random, &impl_->ctrDrbg);
    mbedtls_ssl_conf_authmode(&impl_->conf, MBEDTLS_SSL_VERIFY_NONE);
    if (mbedtls_ssl_conf_own_cert(&impl_->conf, &impl_->srvcert, &impl_->pkey) != 0) {
        PSC_LOG_ERROR("PHONEMIC", "conf_own_cert failed; phone mic disabled");
        impl_->freeStructs();
        return false;
    }

    char portStr[8] {};
    std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port_));

    // Manual BSD-socket listener (mbedtls_net_bind relies on getaddrinfo, which the Orbis
    // TLS client code also avoids). We only use mbedtls for the TLS layer over this fd.
    const int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        PSC_LOG_ERROR("PHONEMIC", "socket() failed; phone mic disabled");
        impl_->freeStructs();
        return false;
    }
    int reuse = 1;
    ::setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port_);
    if (::bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(lfd, 4) != 0) {
        PSC_LOG_ERROR("PHONEMIC",
                      std::string("Failed to bind/listen port ") + portStr + "; phone mic disabled");
        ::close(lfd);
        impl_->freeStructs();
        return false;
    }
    const int lflags = ::fcntl(lfd, F_GETFL, 0);
    if (lflags >= 0) {
        ::fcntl(lfd, F_SETFL, lflags | O_NONBLOCK);
    }
    impl_->listenCtx.fd = lfd;  // mbedtls_net_free() will close it on teardown.

    running_.store(true, std::memory_order_release);
    if (!thread_.start([this]() { acceptLoop(); })) {
        running_.store(false, std::memory_order_release);
        impl_->freeStructs();
        PSC_LOG_ERROR("PHONEMIC", "Failed to start accept thread; phone mic disabled");
        return false;
    }

    PSC_LOG_INFO("PHONEMIC", "Phone mic ready -- on your phone browse to https://" +
                                 (ip.empty() ? std::string("<ps4-ip>") : ip) + ":" + portStr +
                                 " then tap Show Details -> visit this website to accept the cert");
    return true;
}

void PhoneMicServer::acceptLoop() {
    while (running_.load(std::memory_order_relaxed)) {
        const int cfd = ::accept(impl_->listenCtx.fd, nullptr, nullptr);
        if (cfd < 0) {
            // EAGAIN/EWOULDBLOCK on a non-blocking listener means no pending connection.
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        const int cflags = ::fcntl(cfd, F_GETFL, 0);
        if (cflags >= 0) {
            ::fcntl(cfd, F_SETFL, cflags | O_NONBLOCK);
        }
        mbedtls_net_context client;
        mbedtls_net_init(&client);
        client.fd = cfd;

        mbedtls_ssl_context ssl;
        mbedtls_ssl_init(&ssl);

        bool phoneWasActive = false;
        bool established = false;
        do {
            if (mbedtls_ssl_setup(&ssl, &impl_->conf) != 0) {
                break;
            }
            mbedtls_ssl_set_bio(&ssl, &client, mbedtls_net_send, mbedtls_net_recv, nullptr);

            // Handshake (non-blocking; bounded).
            int hs;
            int guard = 0;
            while ((hs = mbedtls_ssl_handshake(&ssl)) != 0) {
                if (hs != MBEDTLS_ERR_SSL_WANT_READ && hs != MBEDTLS_ERR_SSL_WANT_WRITE) {
                    break;
                }
                if (!running_.load(std::memory_order_relaxed) || ++guard > 2000) {
                    hs = -1;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (hs != 0) {
                break;
            }
            established = true;

            // Read the HTTP request headers.
            std::string req;
            unsigned char buf[2048];
            int reqGuard = 0;
            while (req.find("\r\n\r\n") == std::string::npos) {
                const int n = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
                if (n > 0) {
                    req.append(reinterpret_cast<char*>(buf), static_cast<size_t>(n));
                    if (req.size() > 16384) {
                        break;
                    }
                    continue;
                }
                if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                    if (!running_.load(std::memory_order_relaxed) || ++reqGuard > 2000) {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    continue;
                }
                break;  // EOF or error
            }

            const bool isWsUpgrade =
                !headerValue(req, "sec-websocket-key").empty() &&
                req.find("pgrade") != std::string::npos;  // "Upgrade" / "upgrade"

            if (isWsUpgrade) {
                const std::string accept = wsAcceptKey(headerValue(req, "sec-websocket-key"));
                const std::string resp =
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
                mbedtls_ssl_write(&ssl, reinterpret_cast<const unsigned char*>(resp.data()),
                                  resp.size());
                audio_->setPhoneMicActive(true);
                phoneWasActive = true;
                runWebSocket(&ssl);
            } else {
                std::string body = kMicPageHtml;
                std::ostringstream resp;
                resp << "HTTP/1.1 200 OK\r\n"
                     << "Content-Type: text/html; charset=utf-8\r\n"
                     << "Content-Length: " << body.size() << "\r\n"
                     << "Connection: close\r\n\r\n"
                     << body;
                const std::string out = resp.str();
                size_t sent = 0;
                int wGuard = 0;
                while (sent < out.size() && running_.load(std::memory_order_relaxed)) {
                    const int w = mbedtls_ssl_write(
                        &ssl, reinterpret_cast<const unsigned char*>(out.data() + sent),
                        out.size() - sent);
                    if (w > 0) {
                        sent += static_cast<size_t>(w);
                    } else if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) {
                        if (++wGuard > 2000) {
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    } else {
                        break;
                    }
                }
            }
        } while (false);

        if (phoneWasActive && audio_) {
            audio_->setPhoneMicActive(false);
        }
        if (established) {
            mbedtls_ssl_close_notify(&ssl);
        }
        mbedtls_ssl_free(&ssl);
        mbedtls_net_free(&client);
    }
}

// Read exactly `len` bytes from the TLS stream. Returns false on EOF/error/stop.
bool PhoneMicServer::readExact(void* sslPtr, unsigned char* dst, size_t len) {
    mbedtls_ssl_context* ssl = static_cast<mbedtls_ssl_context*>(sslPtr);
    size_t got = 0;
    int guard = 0;
    while (got < len) {
        const int n = mbedtls_ssl_read(ssl, dst + got, len - got);
        if (n > 0) {
            got += static_cast<size_t>(n);
            guard = 0;
            continue;
        }
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (!running_.load(std::memory_order_relaxed) || ++guard > 4000) {
                return false;  // ~20s idle cap
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        return false;  // EOF or error
    }
    return true;
}

void PhoneMicServer::runWebSocket(void* sslPtr) {
    mbedtls_ssl_context* ssl = static_cast<mbedtls_ssl_context*>(sslPtr);
    std::vector<int16_t> pcm;
    pcm.reserve(8192);

    while (running_.load(std::memory_order_relaxed)) {
        unsigned char hdr[2];
        if (!readExact(ssl, hdr, 2)) {
            break;
        }
        const uint8_t opcode = hdr[0] & 0x0F;
        const bool masked = (hdr[1] & 0x80) != 0;
        uint64_t payloadLen = hdr[1] & 0x7F;

        if (payloadLen == 126) {
            unsigned char ext[2];
            if (!readExact(ssl, ext, 2)) {
                break;
            }
            payloadLen = (static_cast<uint64_t>(ext[0]) << 8) | ext[1];
        } else if (payloadLen == 127) {
            unsigned char ext[8];
            if (!readExact(ssl, ext, 8)) {
                break;
            }
            payloadLen = 0;
            for (int i = 0; i < 8; ++i) {
                payloadLen = (payloadLen << 8) | ext[i];
            }
        }

        // Reject absurd frames (a 20 ms mono frame is 1920 bytes; allow generous batching).
        if (payloadLen > 1 << 20) {
            break;
        }

        unsigned char mask[4] = {0, 0, 0, 0};
        if (masked && !readExact(ssl, mask, 4)) {
            break;
        }

        std::vector<unsigned char> payload(static_cast<size_t>(payloadLen));
        if (payloadLen > 0 && !readExact(ssl, payload.data(), payload.size())) {
            break;
        }
        if (masked) {
            for (size_t i = 0; i < payload.size(); ++i) {
                payload[i] ^= mask[i & 3];
            }
        }

        if (opcode == 0x8) {  // close
            break;
        } else if (opcode == 0x9) {  // ping -> pong (server frames are unmasked)
            std::vector<unsigned char> pong;
            pong.push_back(0x8A);
            pong.push_back(static_cast<unsigned char>(std::min<size_t>(payload.size(), 125)));
            pong.insert(pong.end(), payload.begin(),
                        payload.begin() + std::min<size_t>(payload.size(), 125));
            mbedtls_ssl_write(ssl, pong.data(), pong.size());
        } else if (opcode == 0x2 || opcode == 0x0) {  // binary (PCM16LE mono) / continuation
            const size_t samples = payload.size() / 2;
            if (samples > 0 && audio_) {
                // PCM16 little-endian -> int16_t (PS4 is little-endian; memcpy is safe).
                pcm.resize(samples);
                std::memcpy(pcm.data(), payload.data(), samples * 2);
                audio_->pushPhoneMicPcm48kMono(pcm.data(), samples);
            }
        }
        // text frames (opcode 0x1) are ignored.
    }
}

void PhoneMicServer::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        // Not running, but ensure structs are released if start() half-initialized.
        if (impl_ && impl_->structsInit && !thread_.joinable()) {
            impl_->freeStructs();
        }
        return;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    if (audio_) {
        audio_->setPhoneMicActive(false);
    }
    if (impl_) {
        impl_->freeStructs();
    }
}

}  // namespace pscordia
