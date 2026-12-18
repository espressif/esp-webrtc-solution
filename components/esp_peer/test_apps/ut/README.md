# `peer_demo` Unit Test Guide

Regression and issue verification suite for `esp_peer` (`peer_demo`), covering:

| Scenario | What It Verifies |
| --- | --- |
| `ut_local` (`-mode local`) | On-device dual-peer: **Issue #213** (`1500 ms` DTLS quiet delivery `< 250 ms`) + bidirectional `4 x 4 KB` SCTP burst (no PC needed). |
| `retrans` | **Issues #213 & #214 / old RETRANS**: controlled DTLS client (`a=setup:active`), drops `ClientHello` for `--drop-hs-ms` (`1500`, `4500`, `13800 ms`), verifies retransmits/timeout-reset, post-quiet `0`-retransmit delivery, and `8 KB` SCTP both ways. |
| `controlling` | ESP32 as ICE controlling / SDP offerer + `1500 ms` quiet check + `4 x 8 KB` / `8 KB` bidirectional SCTP. |
| `stun` | STUN-only ICE (`stun:<host>:3478`) + bidirectional `8 KB` SCTP. |
| `turn-udp` | TURN-UDP relay-only (`turn:<host>:3478?transport=udp`) + `8 KB` SCTP; asserts relay pair selected. |
| `turn-tcp` | TURN-TCP relay-only (`turn:<host>:3478?transport=tcp`) + `4 x 8 KB` SCTP; asserts `relayProtocol === 'tcp'`. |
| `turns` | TURNS-TLS relay-only (`turns:<host>:5349?transport=tcp`) + `8 KB` SCTP (requires `CONFIG_ESP_TLS_INSECURE=y` and `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY=y` in `sdkconfig`; use `--browser-turn-tcp` if browser does not trust local CA). |
| `sctp-drop` | UDP proxy drops `SCTP DATA` packets in both directions (`Browser -> ESP32` and `ESP32 -> Browser`) and verifies gap-SACK + retransmission + byte-exact `4 x 8 KB` / `8 KB` delivery. |
| `nack` | Bidirectional `G.711A` RTP audio with proxy dropping inbound & outbound RTP packets, verifying RTCP NACK recovery. |
| `twcc` | Bidirectional `G.711A` audio with TWCC enabled; verifies Chromium TWCC RTCP feedback triggers `on_twcc` (`twcc_cnt > 0`, `twcc_bps > 0`). |
| `remb` | ESP32 sends `H.264` to Chromium (`recvonly` video, TWCC stripped); verifies Chromium `goog-remb` triggers `on_remb` (`remb_cnt > 0`, `remb_bps >= 10000`). |

---

## 1. Set Up PC Environment

1. **Install Node.js (v18+)** and **Python 3 (3.10+)**.
2. **Install Python serial library**:
   ```bash
   pip install pyserial
   ```
3. **Install Node.js / Puppeteer dependencies** in `ut/`:
   ```bash
   cd components/esp_peer/test_apps/ut
   npm install
   ```
   *(If Chromium is already cached in `~/.cache/puppeteer` or installed elsewhere, set `PUPPETEER_SKIP_DOWNLOAD=1` before `npm install` or export `PUPPETEER_EXECUTABLE_PATH=/path/to/chrome`.)*
4. **Start coturn (needed for `stun`, `turn-udp`, `turn-tcp`, `turns`)**:
   Coturn on port `3478` (`5349` for TLS) with `espuser:esppass` can be started using `turn/start_turn.sh` (from `esp-webrtc` `components/pctest/sctp_ut/turn/start_turn.sh`) or any standard coturn container on `--network host`.
5. **Network**: Ensure the PC and ESP32 are on the same Wi-Fi LAN (your AP; do not commit the SSID or password), and TCP port `8080` + UDP ports `3478` / ephemeral ports are reachable on the PC.

---

## 2. Build & Flash `peer_demo` on ESP32-S3

```bash
. ~/esp/idf_v55/esp-idf/export.sh
cd components/esp_peer/test_apps
idf.py set-target esp32s3
idf.py -p /dev/ttyUSB0 build flash
```

---

## 3. Run Unit Tests

### Automated Runner (`ut/test.py`)

```bash
cd components/esp_peer/test_apps

# 1. On-device only (no Wi-Fi / PC browser required)
python3 ut/test.py -port /dev/ttyUSB0 -mode local

# 2. Full basic regression suite (local + retrans + controlling + stun + turn-udp + turn-tcp + sctp-drop + nack)
python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> -mode all -suite basic

# 3. Sweep all Issue #214 ClientHello drop durations (1.5s, 4.5s, 13.8s)
python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> -mode pc -scenarios retrans -drop_hs_ms 1500,4500,13800

# 4. Run a single scenario (e.g. turn-tcp or nack or sctp-drop)
python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> -mode pc -scenarios turn-tcp
```

### Manual Mode (`ut/harness.mjs` + ESP32 Serial Console)

1. Start the PC JS harness:
   ```bash
   cd components/esp_peer/test_apps/ut
   node harness.mjs --scenario sctp-drop --port 8080
   ```
2. On the ESP32 serial console (`idf.py monitor`):
   ```text
   esp> stop
   esp> wifi <ssid> <password>
   esp> ut_pc http://<PC_LAN_IP>:8080
   ```
