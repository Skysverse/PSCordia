# Phone-Mic Bridge — Design

## Intent / why
The PS4 has no native Bluetooth audio, so AirPods and Bluetooth headsets cannot be used
as the console microphone. Users who stream via Go Live still want to talk. The bridge
lets a **phone** be the microphone (where Bluetooth/AirPods work perfectly) while the PS4
keeps streaming — all on a **single Discord account**, avoiding the two-account workaround.

## Goals
- Single account: PS4 streams + the user's voice, sourced from the phone.
- No extra hardware on the PS4; no app to install on the phone (browser only).
- Off-path and fail-safe: never blocks or crashes the daemon.

## Non-goals / anti-goals
- Not a general remote-audio system; LAN only.
- Not multi-phone; one phone at a time.
- Must not regress the existing hardware-mic path or the Go Live capture work.

## Constraints
- Browsers only expose `getUserMedia()` on a **secure origin** → the PS4 must serve
  **HTTPS** (self-signed; the user accepts the warning once).
- TLS stack available on Orbis is **mbedTLS** (libssl/OpenSSL TLS is not used here).
- `mbedtls_net_bind`/`getaddrinfo` are avoided on Orbis (the TLS client uses manual BSD
  sockets); the server does the same.

## Approaches considered
1. **Second account on the phone** (zero code). Works today but shows two participants and
   needs a throwaway account. Rejected as the *product*, kept as the documented fallback.
2. **Phone as a network mic feeding the existing voice pipeline** (chosen). Single account;
   reuses the whole VAD→Opus→DAVE→RTP send path unchanged.
3. **USB Bluetooth dongle.** Hardware dependency, out of scope.

## How it works (the decided design)
- **Injection point:** `Ps4Audio` gains a second SPSC ring (`phoneMicRing_`) plus an active
  flag. `readMicFrame48kMono()` — the single point the voice `mediaLoop` pulls mic frames
  from — drains the phone ring instead of the hardware ring when a phone is connected.
  Everything downstream (VAD, Opus encode, DAVE E2EE, RTP) is untouched. Reverting on
  disconnect is instant (the HW capture thread never stopped).
- **Server:** `PhoneMicServer` (daemon) runs an mbedTLS HTTPS server on a manual BSD socket.
  `GET /` serves a one-file mic page; a WebSocket upgrade carries 48 kHz mono **PCM16LE**
  binary frames, which are pushed into `phoneMicRing_`. Producer = server thread, consumer =
  `mediaLoop` — a clean single-producer/single-consumer pair.
- **Certificate:** generated once at runtime (RSA-2048 self-signed) and cached under
  `/data/pscordia`. The generation path is compiled out gracefully if the toolchain's
  mbedTLS lacks cert-write support (the server then disables itself; the daemon is fine).
- **Phone page:** captures the mic, resamples to 48 kHz mono, converts to PCM16, and streams
  over the same-origin WebSocket. No external resources.
- **Config:** `phone_mic { enabled (default true), port (default 8765) }`.

## Left to the builder / notes
- Fail-safe everywhere: any bind/cert/handshake failure logs and disables the feature only.
- One phone at a time (serial accept loop); sufficient for the use case.
- Unverified on hardware — to be confirmed on the user's PS4 (firmware 13.52).
