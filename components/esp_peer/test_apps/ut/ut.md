# `esp_peer` (`peer_demo`) Unit Test Guide (`ut.md`)

Detailed preparation, build, flashing, execution, and troubleshooting guide for the `esp_peer` unit test suite on ESP32 targets (ESP32-S3 verified across **ESP-IDF v5.5** and **ESP-IDF v6.0**).

---

## 1. Test Architecture Overview

The `esp_peer` unit test application (`components/esp_peer/test_apps/`) has two complementary modes implemented in `main/peer_ut.c`:

1. **On-Device Dual-Peer Local Suite (`ut_local`)**
   - Runs two independent `esp_peer` instances (`Controlling` on Core 0, `Controlled` on Core 1) over the local lwIP network interface (`SoftAP` `192.168.4.1` or `STA` IP) with **zero PC browser or external server dependencies**.
   - Exercises media codecs, RTP transformers, DataChannels, TWCC, PLI, REMB, SDP/ICE RFC compliance, renegotiation, and API error guards directly on target hardware.
2. **ESP32 ↔ PC Chromium Interop & Fault-Injection Suite (`ut_pc` + `ut/harness.mjs`)**
   - `ut/harness.mjs` starts a local HTTP signaling server (`http://<PC_LAN_IP>:8080`), launches headless Chromium (`RTCPeerConnection`), and optionally inserts a **UDP fault-injection proxy** between the ESP32 and Chromium to deterministically drop DTLS `ClientHello`, `SCTP DATA`, or `RTP` packets.
   - `ut/test.py` automates serial control (`stop`, `ut_local`, `wifi`, `ut_pc`) and collects pass/fail assertions from both the ESP32 UART log and Chromium `RTCPeerConnection.getStats()`.

---

## 2. Environment Preparation

### 2.1 Python & Serial Port Permissions

1. Python 3.10+ with `pyserial` installed in the active Python environment (or use your ESP-IDF Python environment, which includes `pyserial`):
   ```bash
   pip install pyserial
   ```
2. Ensure your user can access `/dev/ttyUSB0` (or `/dev/ttyACM0`):
   ```bash
   sudo usermod -aG dialout $USER   # re-login if newly added
   ls -l /dev/ttyUSB0
   ```

### 2.2 Node.js, Puppeteer & Chromium (Required for `-mode pc` / `-mode all`)

1. Install Node.js v18+ and install dependencies inside `ut/`:
   ```bash
   cd components/esp_peer/test_apps/ut
   npm install
   ```
2. If Chrome/Chromium is already cached or installed elsewhere on the machine, avoid re-downloading by setting one of:
   ```bash
   export PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer"
   # OR point directly to a local binary:
   export PUPPETEER_EXECUTABLE_PATH=/usr/bin/google-chrome
   ```

### 2.3 Network & Coturn Server (Required for `stun`, `turn-udp`, `turn-tcp`, `turns`)

1. Connect the PC and ESP32 to the same 2.4 GHz Wi-Fi LAN (set your own SSID and password; do not commit them) with client isolation disabled.
2. Ensure the PC firewall allows:
   - TCP `8080` (or `--http_port`) for `ut/harness.mjs` signaling.
   - UDP ephemeral ports for WebRTC / UDP proxy.
   - TCP/UDP `3478` (STUN/TURN) and TCP `5349` (TURNS) when testing relay scenarios.
3. Start Coturn on the PC (credentials `espuser:esppass`):
   ```bash
   # Example using host-networked coturn container
   docker run -d --name coturn --network host coturn/coturn \
     -n --log-file=stdout --listening-port=3478 --tls-listening-port=5349 \
     --realm=esp.local --user=espuser:esppass --lt-cred-mech --fingerprint
   ```
   > For `turns` on ESP32, `sdkconfig` must enable `CONFIG_ESP_TLS_INSECURE=y` and `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY=y` when using a self-signed Coturn certificate (plus `--browser-turn-tcp` if the PC browser does not trust the Coturn CA).

---

## 3. Building & Flashing on ESP-IDF v5.x and v6.x

Always clear prior IDF environment variables before switching between ESP-IDF v5.5 and v6.0 in the same shell.

### 3.1 ESP-IDF v5.5 (`~/esp/idf_v55/esp-idf`)

```bash
unset IDF_PATH IDF_TOOLS_PATH IDF_PYTHON_ENV_PATH OPENOCD_SCRIPTS ESP_IDF_VERSION 2>/dev/null || true
source ~/esp/idf_v55/esp-idf/export.sh
cd components/esp_peer/test_apps

# Clean build when switching from another IDF version
rm -rf build sdkconfig sdkconfig.old
idf.py set-target esp32s3
idf.py -p /dev/ttyUSB0 build flash
```

### 3.2 ESP-IDF v6.0 (`~/esp/v60/esp-idf`)

```bash
unset IDF_PATH IDF_TOOLS_PATH IDF_PYTHON_ENV_PATH OPENOCD_SCRIPTS ESP_IDF_VERSION 2>/dev/null || true
source ~/esp/v60/esp-idf/export.sh
cd components/esp_peer/test_apps

# Clean build when switching from IDF v5.x
rm -rf build sdkconfig sdkconfig.old
idf.py set-target esp32s3
idf.py -p /dev/ttyUSB0 build flash
```

> **Note on `sdkconfig` / IDF v5 & v6 compatibility**:
> - `test_apps/sdkconfig.defaults.esp32s3` uses `80 MHz` QIO flash and `80 MHz` Octal PSRAM so it compiles cleanly with zero `#warning` errors under both ESP-IDF v5.5 and ESP-IDF v6.0.
> - `peer_ut.c` uses a self-contained JSON parser so it builds cleanly on both IDF v5.5 and IDF v6.0 without external `cJSON` component-manager dependencies.
> - `components/esp_peer/CMakeLists.txt` automatically selects `src/dtls_srtp.c` on IDF v5.x and `src/dtls_srtp_v6.c` (PSA Crypto + `MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS`) on IDF v6.x.

---

## 4. Test Coverage Catalog

### 4.1 Local On-Device Cases (`ut_local` / `ut_local <case>`)

Running `ut_local` (with no arguments) executes all 9 cases sequentially (~25–35 seconds total):

| Case Name | Subsystems & APIs Covered | Key Pass Criteria |
| --- | --- | --- |
| `sctp` | DTLS-SRTP + SCTP DataChannel (Issue `#213`) | `1500 ms` quiet period followed by message delivery `< 250 ms` one-way; bidirectional `4 x 4 KB` bulk byte-verified (`0` bad). |
| `codecs` | `G.711A`, `G.711U`, `Opus` (PT 111, incl. `1100 B` near-MTU), `H.264` (incl. `2200 B` FU-A), `MJPEG` (RFC 2435), `codec_caps`, `on_audio_info`, `on_video_info` | Bidirectional `G.711A + H.264` passes byte-level check; asymmetric `G.711U + MJPEG` ↔ `G.711A + H.264` via `codec_caps` delivers valid SOI..EOI JPEG & H.264; bidirectional Opus opaque RTP verifies `on_audio_info` `48000/2` and near-MTU payload integrity. |
| `transformer` | `esp_peer_set_rtp_transformer` (`SENDER` & `RECEIVER`), in-place & out-of-place | In-place XOR (`in_place=true`) works for audio+video; `ESP_PEER_ERR_WRONG_STATE` returned if called while `CONNECTED`; out-of-place (`in_place=false`, `+4 B` magic trailer) allocates & strips cleanly; `NULL` disables transform. |
| `dc` | `manual_ch_create`, `esp_peer_create_data_channel`, `esp_peer_close_data_channel`, `on_channel_open`, `on_channel_close` | No auto-channel opens when `manual_ch_create=true`; opens `RELIABLE` (`"rel-ctrl"`) & `PARTIAL_RELIABLE_RETX` (`"unrel-retx"`); `STRING` + binary `DATA` verified; symmetric `RE-CONFIG` close fires `on_channel_close`. |
| `twcc` | `SEND_ONLY` / `RECV_ONLY`, `twcc_cfg`, `on_twcc`, `pli_send_interval`, `ice_use_lite_mode`, `esp_peer_query`, `keep_role` + `esp_peer_disconnect` | `SEND_ONLY`/`RECV_ONLY` rejects `esp_peer_send_audio` on `RECV_ONLY`; `on_twcc` reports `sent_packets`, `recv_packets`, `recved_size`, `recv_bitrate > 0`, `lost_ratio`; `PLI` fires; reconnect succeeds; TWCC-omitted peer yields `twcc_rx_cnt == 0`. |
| `remb` | `peer_send_remb`, `rtcp_get_remb`, `rtcp_parse_remb`, `on_remb` gating, TWCC mutual exclusion | Bidirectional REMB reports sane `bitrate >= 10000` & `ssrc != 0`; `on_remb == NULL` suppresses REMB send (`cnt == 0`); enabling TWCC skips REMB (`twcc > 0 && remb == 0`). |
| `sdp` | SDP, ICE, and data-channel compliance, plus `esp_peer_get_ice_summary` | Verifies `a=tls-id:` presence & rotation, `a=setup:actpass`, `a=ice-options:ice2`, `m=application 9`, `a=sctp-port`, `a=max-message-size` (`ESP_PEER_ERR_OVER_LIMITED` on `262145 B`), `sdes:mid`, `a=ice-mismatch` abort, unsolicited `rtcp-mux`/`rtcp-fb` omission, non-`SAVPF` rejection, and `esp_peer_get_ice_summary`. |
| `renego` | API guards & live SDP renegotiation | `NULL`/invalid-arg checks on `open`/`set_rtp_transformer`/`send_msg`; toggling `a=sendrecv` ↔ `a=inactive` fires `REMOTE_AUDIO_TRACK_REMOVED` & `REMOTE_AUDIO_TRACK_ADDED` without tearing down DTLS. |
| `reuse` | Same `esp_peer` handle, 3 connect / media / disconnect rounds | Each round exchanges audio, video, and a data-channel string after `esp_peer_disconnect` + `esp_peer_new_connection`. |

### 4.2 PC Browser Interop & Fault-Injection Scenarios (`ut_pc`)

| Scenario | ESP32 Role | Fault Injection / Path | Key Pass Criteria |
| --- | --- | --- | --- |
| `retrans` | Answer (`active`) | Drops DTLS `ClientHello` for `--drop_hs_ms` (`1500`/`4500`/`13800 ms`), then `--quiet_ms` (`1500 ms`) | `>= 3` ClientHellos retransmitted; `0` SCTP retransmits after quiet; `4 x 8 KB` + `8 KB` SCTP OK. |
| `controlling` | Offer (`actpass`) | `1500 ms` DTLS ClientHello drop + `1500 ms` quiet | ICE/DTLS recover; `1` DTLS AppData after quiet; `4 x 8 KB` + `8 KB` SCTP OK. |
| `stun` | Answer | `stun:<host>:3478` | STUN reflexive pair connects + bidirectional `8 KB` SCTP OK. |
| `turn-udp` | Answer | `turn:<host>:3478?transport=udp` (`RELAY` policy) | `candidate-pair` reports `relay` + bidirectional `8 KB` SCTP OK. |
| `turn-tcp` | Answer | `turn:<host>:3478?transport=tcp` (`RELAY` + `tcp_support`) | `relayProtocol === 'tcp'` + bidirectional `8 KB` SCTP OK. |
| `turns` | Answer | `turns:<host>:5349?transport=tcp` (`RELAY` + TLS) | TURNS relay connects + bidirectional `8 KB` SCTP OK. |
| `sctp-drop` | Answer | UDP proxy drops inbound & outbound `SCTP DATA` | `sctp_dropped_in >= 1`, `sctp_dropped_out >= 1`, gap-SACK retransmission delivers byte-exact `4 x 8 KB` + `8 KB`. |
| `nack` | Answer | Bidirectional `G.711A`; proxy drops inbound & outbound RTP | `rtp_dropped_in >= 1`, `rtp_dropped_out >= 1`, Chromium `outboundRetx > 0` & `inboundPkts >= 20`. |
| `twcc` | Answer | Bidirectional `G.711A` with `twcc_cfg.enable = true` | `on_twcc` fires (`twcc_cnt >= 1`, `twcc_bps >= 1000`) + SCTP bulk OK. |
| `remb` | Answer | ESP32 sends `H.264` (`SEND_ONLY`), TWCC stripped in Chromium offer | Chromium `inboundVideoPkts > 0`, `goog-remb` fires `on_remb` (`remb_cnt >= 1`, `remb_bps >= 10000`) + SCTP bulk OK. |

---

## 5. Running the Tests

### 5.1 Automated Runner (`ut/test.py`)

```bash
cd components/esp_peer/test_apps

# 1. Local on-device suite only (no Wi-Fi, no browser, ~20 s)
python3 ut/test.py -port /dev/ttyUSB0 -mode local

# 2. Full basic suite (local + retrans + controlling + stun + turn-udp + turn-tcp + sctp-drop + nack + twcc + remb)
PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer" \
  python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> -mode all -suite basic

# 3. Run specific PC scenarios (e.g. without Coturn)
PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer" \
  python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> \
  -mode pc -scenarios retrans,controlling,sctp-drop,nack,twcc,remb

# 4. Sweep Issue #214 ClientHello drop durations (1.5 s, 4.5 s, 13.8 s)
PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer" \
  python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> \
  -mode pc -scenarios retrans -drop_hs_ms 1500,4500,13800

# 5. Include TURNS-TLS (requires Coturn on port 5349 + insecure TLS flags in sdkconfig)
PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer" \
  python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> \
  -mode pc -scenarios turns --browser-turn-tcp
```

### 5.2 Manual Console Mode (`idf.py monitor` / Serial Terminal)

1. Start the PC harness when testing a PC scenario:
   ```bash
   cd components/esp_peer/test_apps/ut
   PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer" node harness.mjs --scenario remb --port 8080
   ```
2. On the ESP32 console (`esp>` prompt):
   ```text
   esp> stop
   esp> ut_local                 # Run all 9 local on-device cases
   esp> ut_local transformer     # Run a single local case (sctp|codecs|transformer|dc|twcc|remb|sdp|renego|reuse)
   esp> wifi <ssid> <password>
   esp> ut_pc http://<PC_LAN_IP>:8080
   ```

---

## 6. Expected Output

A successful `ut_local` run prints one `[UT] PASS ...` line per case followed by `[UT] PASS ut_local cases=9`:

```text
I (xxxx) PEER_UT: [UT] PASS case_sctp_quiet_bulk one_way_ms=2 bulk=4x4KB
I (xxxx) PEER_UT: [UT] PASS case_audio_video_codecs G711A/U + H264(FUA) + MJPEG + Opus + codec_caps
I (xxxx) PEER_UT: [UT] PASS case_rtp_transformer in_place=10/10 oop=10/10
I (xxxx) PEER_UT: [UT] PASS case_data_channels_api manual+rel+unrel+bin+close
I (xxxx) PEER_UT: [UT] PASS case_dir_twcc_pli_lite_reconnect pli=2 twcc=2(16 pkts, 189025 bps)
I (xxxx) PEER_UT: [UT] PASS case_twcc_omit_disabled (twcc=0 arx=6)
I (xxxx) PEER_UT: [UT] PASS case_remb_send_recv_and_gates send+recv+null_gate+twcc_excl
I (xxxx) PEER_UT: [UT] PASS case_sdp_compliance tls_id+ice_mismatch+sctp_port+max_msg+savpf
I (xxxx) PEER_UT: [UT] PASS case_renego_and_api_guards rem=1 add=1
I (xxxx) PEER_UT: [UT] PASS case_reuse_conn rounds=3
I (xxxx) PEER_UT: [UT] PASS ut_local cases=9
PASS: ut_local
```

---

## 7. Troubleshooting

* **Serial port busy or wrong `pyserial` import**: Ensure no `idf.py monitor` / `screen` holds `/dev/ttyUSB0`, and invoke `test.py` with the Python interpreter that has `pyserial` (e.g. `~/.espressif/python_env/idf5.5_py3.10_env/bin/python` or `idf6.2_py3.10_env/bin/python`).
* **Auto-demo interferes after reset**: `peer_demo` waits `1.5 s` after boot before starting `run_demo()`. `test.py` sends `stop` automatically; in manual mode, type `stop` right after `esp>` appears.
* **Puppeteer cannot find Chrome**: Export `PUPPETEER_CACHE_DIR="$HOME/.cache/puppeteer"` or `PUPPETEER_EXECUTABLE_PATH=/path/to/chrome` (or run `npx puppeteer browsers install chrome` inside `ut/`).
* **Switching between IDF v5.x and IDF v6.x fails in CMake**: Always delete `build/`, `sdkconfig`, and `sdkconfig.old` (`rm -rf build sdkconfig sdkconfig.old`) and `unset IDF_PATH IDF_TOOLS_PATH IDF_PYTHON_ENV_PATH OPENOCD_SCRIPTS ESP_IDF_VERSION` before sourcing the other IDF `export.sh`. On IDF v6.x with `sdkconfig.defaults.esp32s3` (120 MHz QSPI HPM), include `CONFIG_COMPILER_DISABLE_DEFAULT_ERRORS=y` so IDF's `#warning High Performance Mode` does not fail `-Werror=cpp`.
* **`turn-*` / `stun` timeouts**: Verify Coturn is running (`docker ps`), UDP/TCP `3478` and `5349` are open in the host firewall, and `-host` matches the LAN IP reachable by the ESP32 (`162.168.x.x` / `192.168.x.x`, not `127.0.0.1`).
