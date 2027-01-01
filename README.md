<div align="center">

<img src="docs/images/banner.png" alt="PSCordia — Native C++17 Discord client for jailbroken PS4 (GoldHEN)" width="100%" />

**Native C/C++17 Discord client for jailbroken PlayStation 4 (GoldHEN)**  
*Background DAVE E2EE Voice inside games (FW 9.00–12.52+) · 4-Column 1080p UI · 5 Live Themes · 720p30 Watch Streams · 25K+ Game Rich Presence*

[![Platform](https://img.shields.io/badge/Platform-PS4%20FW%209.00--12.52%2B%20%2F%20GoldHEN-003087?logo=playstation)](https://github.com/sedsujim/PSCordia)
[![PKG-Zone](https://img.shields.io/badge/PKG--Zone-4.4K%2B%20Downloads-23A55A)](https://pkg-zone.com/details/PSCD00001)
[![Voice](https://img.shields.io/badge/Voice-DAVE%20E2EE%20%2B%20libopus-5865F2?logo=discord)](docs/DESIGN.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

[Download Latest Release](https://github.com/sedsujim/PSCordia/releases/latest) · [PKG-Zone Store](https://pkg-zone.com/details/PSCD00001) · [🇪🇸 Leer en Español](README_ES.md) · [Technical Design](docs/DESIGN.md) · [Security](SECURITY.md)

<br />

<img src="docs/images/tour.gif" alt="PSCordia v1.6.0 tour: 4-column chat, live theme switching, Voice Stage Grid, and Email/Wi-Fi QR Login" width="860" />

<sub>*Screenshots & tour rendered directly from PSCordia's native SDL2 UI using an invented demo account (zero personal data).*</sub>

</div>

| Chat & Members Sidebar | 1080p Voice Stage Grid |
| :---: | :---: |
| ![PSCordia 4-column chat with quotes, code blocks, inline VC peers, and members panel](docs/images/chat.png) | ![PSCordia 3x2 Voice Stage Grid with pulsing speaking rings and per-user volume](docs/images/voice.png) |
| **5 Live Themes & Audio Chime Tester** | **Direct Email/2FA & Wi-Fi QR Login** |
| ![PSCordia Settings overlay showing PS4 Blue theme swatches and live audio output port](docs/images/settings.png) | ![PSCordia dual login modal with Email/Password and zero-CAPTCHA Wi-Fi QR code](docs/images/login.png) |

---

## Why PSCordia?

On PlayStation 4 (Orbis OS), launching a retail game closes or suspends the previous foreground app (`eboot.bin`). **PSCordia** keeps your Discord call alive **across FW 9.00, 9.60, 10.01, 11.00, and 12.52+** (no firmware-specific kernel offsets and no BinLoader left open!) using a **dual-process architecture**:

1. **`PSCD00002` — Background System Daemon (`pscordiad.self`):**  
   Registered via `sceSystemServiceRegisterDaemon` (`CATEGORY = gdd`), bundled directly inside the `.pkg` and installed in one click from **`[L3] Settings`** (with GoldHEN FTP enabled). Keeps Discord Gateway, Voice Gateway v8, DAVE E2EE (`discord/libdave` + `mlspp` + OpenSSL 3), `libopus`, PS4 audio, Watch Stream media, and Rich Presence running inside retail games.
2. **`PSCD00001` — 1080p SDL2 Frontend (`PSCordia-DAVE.pkg`):**  
   Lightweight native SDL2 + `SDL2_ttf` client controlled with DualShock 4 (`libScePad`) and the native PS4 keyboard (`libSceImeDialog`). Also runs standalone in **Embedded Mode** straight from PKG-Zone with zero `/system` writes.

---

## Features (v1.6.0)

- **Modern 4-Column 1080p UI & 5 Live Themes:**
  - Server rail, categorized channel sidebar (`TEXT CHANNELS` / `VOICE CHANNELS`) with **inline connected VC participants**, rich chat canvas (quote bars, rounded code blocks, `PS4` badges), and a live **Members / In Voice** panel.
  - Crisp vector SDL2 icons (speaker, hash, mic with muted slash, settings gear) and 5 instant themes in `[L3] Settings`: **Discord Dark**, **Midnight OLED**, **PS4 Blue**, **Emerald Mint**, and **Crimson Obsidian**.
- **Background Voice Calls While Gaming (DAVE E2EE):**
  - Full **Voice Gateway v8**, **DAVE E2EE** (including `OP 21`/`OP 22` passthrough downgrades when non-DAVE clients or bots join), and `aead_xchacha20_poly1305_rtpsize` (`libsodium`).
  - Defaults to `PERSONAL` (`MIX_TO_MAIN`) so audio routes cleanly to both TV/HDMI and headsets, plus an **instant live port switcher & 250ms test chime** right inside `[L3] Settings`.
- **1080p Voice Stage Grid & Watch Streams (720p30):**
  - 3×2 participant grid with pulsing speaking halos, live **TX / RX** meters, per-user volume (`0%–200%`), per-user local mute, and fullscreen FFmpeg H.264 **Spotlight** stream playback.
- **Zero-FTP Sign-In (Email/2FA or Wi-Fi QR):**
  - Sign in straight from your PS4 with **Email + Password (+ 2FA)** — password is never saved to disk — or press **`[R3]`** to scan the **Wi-Fi QR Code** (`http://<PS4-IP>:8088`) from your phone/PC to avoid Discord CAPTCHAs completely.
- **Universal PS4 Game Rich Presence:**
  - Detects active `CUSA*` / `PPSA*` games and streams a compact **25,577-game** Discord detectable index using **< 1 KB RAM** to display official game artwork and live playtime timers.
- **EN / ES Bilingual UI:**
  - Toggle English or Spanish live inside `[L3] Settings`.

---

## Installation (All-in-One PKG)

1. **Install `PSCordia-DAVE.pkg`:**
   - Install directly from **[PKG-Zone / Homebrew Store](https://pkg-zone.com/details/PSCD00001)**, or grab the latest `.pkg` from [GitHub Releases](https://github.com/sedsujim/PSCordia/releases/latest) and install via **GoldHEN -> Package Installer**.
2. **Sign In (No FTP Required):**
   - Open **PSCordia** and press **`[R3]`** to sign in with Email/Password (+ 2FA) or the **Wi-Fi QR Code** on your phone/PC.
3. **Optional — Enable Background Voice Inside Games (`PSCD00002`):**
   - Enable **GoldHEN FTP Server**, open **`[L3] Settings` -> Background Daemon (`PSCD00002`) -> `[X]`**, and reboot the PS4 once.
   - *(Without `PSCD00002`, PSCordia runs in Embedded Mode straight out of the box with zero `/system` writes.)*
4. **Optional — Talk Through Your Phone (Phone Mic Bridge):**
   - The PS4 has no native Bluetooth audio, so AirPods/Bluetooth headsets can't be the PS4 mic. Instead, use your phone as the mic while the PS4 streams — on a single account.
   - It's **on by default**. When `PSCD00002` starts it logs a URL like `https://<PS4-IP>:8765`. On your phone browser, open that URL (same Wi-Fi), **accept the one-time self-signed certificate warning**, tap **Start talking**, and grant microphone access. Your phone's mic (AirPods included) is now your Discord voice.
   - Configurable in `config.json` under `phone_mic` (`enabled`, `port`). HTTPS is required because browsers only allow microphone capture on a secure origin; the certificate is generated once and cached under `/data/pscordia`.

---

## DualShock 4 Controls

| View | Button | Action |
| :--- | :--- | :--- |
| **Classic Chat** | `L1` / `R1` | Switch pane (`Servers` / `Channels` / `Chat`) |
| | `D-Pad Up / Down` | Navigate lists or scroll chat (`Up` at top jumps straight to VCs) |
| | `Cross (X)` | Select server/channel, join VC, or open PS4 keyboard (`Chat`) |
| | `Triangle` / `Square` | Mute mic / Toggle **Available Streams** |
| | `L2` / `R2` | Open **Voice Stage Grid** / Experimental Go Live |
| | `L3` / `R3` / `OPTIONS` | **Settings** / **Login** / **Logs** |
| **Voice Stage** | `D-Pad` | Select participant tile |
| | `L1` / `R1` | Adjust selected user's volume (`0%–200%`) |
| | `Triangle` / `Square` | Mute selected user / Mute your microphone |
| | `Cross (X)` / `Circle` | Watch stream in Spotlight / Leave voice channel |

---

## Building from Source & Showcase Renders

```bash
# PS4 PKG + Daemon (Docker: PacBrew + OpenOrbis + libdave + mlspp)
./scripts/build_pkg.sh --with-dave

# Windows PowerShell
.\scripts\build_pkg.ps1 -WithDave

# Host SDL2 Showcase Media Renderer (Ubuntu / Linux)
cmake -B build-host -G Ninja -DPSCORDIA_BUILD_DEMO_RENDER=ON
cmake --build build-host --target pscordia_demo_render
```

See [`.github/workflows/build-ps4.yml`](.github/workflows/build-ps4.yml) and [`.github/workflows/render-media.yml`](.github/workflows/render-media.yml).

---

## Disclaimer & Security

- **Unofficial Client / Discord ToS:** Automating a personal Discord user account is against Discord's Terms of Service. **Use a secondary account** at your own discretion (bot tokens are also supported).
- **Credentials:** PSCordia never writes passwords to disk — only the session token returned by Discord is stored locally in `/data/pscordia/config.json`. See [`SECURITY.md`](SECURITY.md).
- **Go Live Broadcasting:** *Watching* friends' streams works natively (720p30). *Broadcasting* your PS4 screen is experimental: the PS4 hardware H.264 encoder (`sceVshAvcap*`) requires kernel-level privilege (ptrace-gate patching / a privileged process) that the sandboxed PSCD00002 daemon does **not** have, so a direct capture returns `0x80A7000A`. Instead, run a privileged **capture payload** that serves H.264 Annex B over loopback and PSCordia bridges to it automatically. PSCordia auto-probes `http://127.0.0.1:7520/video.h264` (the [PBS-Payload](https://github.com/seregonwar/PBS-Payload) `pbs.elf` default), then `:9999`, `:8080`, `:8888`; or pin any host/port via `stream.external_source_url` in `config.json` (e.g. `"http://127.0.0.1:7520/video.h264"` or `"mpegts://127.0.0.1:5900"`). The capture payload must match your console's firmware.

---

## A note on AI

To be completely transparent: PSCordia was built heavily with AI-assisted coding. Putting together a native C++17 PS4 client, a background system daemon, FFmpeg video decoding, and cross-compiling OpenSSL 3 + mlspp + libdave for OpenOrbis solo would have taken me months otherwise. Only thing that I didn't make with AI was the logo.

That said, this isn't untested code dumped on GitHub — every release is tested on real PS4 hardware, real bugs reported by the community get fixed quickly, and the full source is MIT-licensed so anyone can inspect it, audit it, or contribute. If something breaks on your firmware, open an issue and I'll look into it!

## License

Released under the [MIT License](LICENSE). Built with [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain), [PacBrew](https://github.com/PacBrew/pacbrew-repo), SDL2, FFmpeg, `libopus`, `libsodium`, `mbedtls`, `libcurl`, and [`discord/libdave`](https://github.com/discord/libdave).
