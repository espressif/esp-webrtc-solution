#!/usr/bin/env python3
"""
UT runner for esp_peer peer_demo.

Scenarios:
  local        On-device Issue #213 post-quiet + bidirectional 4x4KB SCTP (no PC browser needed)
  retrans      Issues #213 & #214 (controlled DTLS client, drops ClientHello, post-quiet read)
  controlling  Controlling/offerer role + bulk SCTP + quiet check
  stun         STUN-only ICE (coturn:3478) + bulk SCTP
  turn-udp     TURN-UDP relay-only + bulk SCTP
  turn-tcp     TURN-TCP relay-only + bulk SCTP
  turns        TURNS-TLS relay-only (port 5349) + bulk SCTP
  sctp-drop    Drops SCTP DATA packets in both directions + verifies recovery
  nack         Audio RTP send/recv with dropped RTP packets + RTCP NACK recovery

Examples:
  python3 ut/test.py -port /dev/ttyUSB0 -mode local
  python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> -suite all
  python3 ut/test.py -port /dev/ttyUSB0 -wifi_ssid <ssid> -wifi_psw <password> -scenarios retrans -drop_hs_ms 1500,4500,13800
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

UT_DIR = Path(__file__).resolve().parent
HARNESS = UT_DIR / "harness.mjs"

# basic = local + these PC scenarios (retrans uses -drop_hs_ms, default 4500)
BASIC_PC_SCENARIOS = [
    "retrans",
    "controlling",
    "stun",
    "turn-udp",
    "turn-tcp",
    "sctp-drop",
    "nack",
    "twcc",
    "remb",
]


def _ipv4_ok(addr: str) -> bool:
    """Lab LAN address. Docker bridge addresses are not reachable from the board."""
    parts = addr.split(".")
    if len(parts) != 4:
        return False
    try:
        octets = tuple(int(part) for part in parts)
    except ValueError:
        return False
    if any(part < 0 or part > 255 for part in octets):
        return False
    if octets[0] in (0, 127) or octets[:2] == (169, 254):
        return False
    # Default docker bridges. 172.16/12 beyond these can still be a lab LAN.
    if octets[0] == 172 and octets[1] in (17, 18):
        return False
    return True


def _iface_ipv4s() -> list[str]:
    ips: list[str] = []
    sys_net = Path("/sys/class/net")
    if not sys_net.is_dir():
        return ips
    for iface in sorted(sys_net.iterdir()):
        name = iface.name
        if name == "lo" or name.startswith(("docker", "br-", "veth", "virbr")):
            continue
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            import fcntl
            import struct
            packed = fcntl.ioctl(sock.fileno(), 0x8915, struct.pack("256s", name.encode()[:15]))
            ips.append(socket.inet_ntoa(packed[20:24]))
        except OSError:
            pass
        finally:
            sock.close()
    return ips


def detect_lan_ip() -> str:
    forced = os.environ.get("UT_HOST_IP", "")
    if forced and _ipv4_ok(forced):
        return forced
    ranked: list[str] = []
    for addr in _iface_ipv4s():
        if _ipv4_ok(addr) and addr not in ranked:
            ranked.append(addr)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.connect(("8.8.8.8", 80))
        guessed = sock.getsockname()[0]
        if _ipv4_ok(guessed) and guessed not in ranked:
            ranked.append(guessed)
    except OSError:
        guessed = ""
    finally:
        sock.close()
    if not ranked:
        print(f"[peer-ut] no lab address in this netns ifaces={_iface_ipv4s()} udp={guessed}", flush=True)
        return ""

    def rank(addr: str) -> tuple[int, str]:
        if addr.startswith("192.168.") or addr.startswith("10."):
            return (0, addr)
        return (1, addr)

    ranked.sort(key=rank)
    return ranked[0]


def _same_subnet(addr: str, sta: str, mask: str) -> bool:
    def parts(text: str) -> tuple[int, int, int, int]:
        return tuple(int(piece) for piece in text.split("."))  # type: ignore[return-value]
    try:
        ip_b, sta_b, mask_b = parts(addr), parts(sta), parts(mask)
    except ValueError:
        return False
    return all((ip_b[i] & mask_b[i]) == (sta_b[i] & mask_b[i]) for i in range(4))


def _text_ips(text: str) -> list[str]:
    return re.findall(r"\b(\d+\.\d+\.\d+\.\d+)\b", text)


def _nsenter_ips() -> list[str]:
    if not shutil.which("nsenter"):
        return []
    try:
        text = subprocess.check_output(
            ["nsenter", "-t", "1", "-n", "ip", "-4", "-o", "addr", "show"],
            text=True, stderr=subprocess.DEVNULL, timeout=5,
        )
    except (OSError, subprocess.SubprocessError):
        return []
    return _text_ips(text)


def _container_id() -> str:
    try:
        info = Path("/proc/self/mountinfo").read_text(errors="replace")
    except OSError:
        info = ""
    match = re.search(r"/docker/containers/([0-9a-f]{12,64})/", info)
    if match:
        return match.group(1)
    try:
        cgroup = Path("/proc/self/cgroup").read_text(errors="replace")
    except OSError:
        return ""
    match = re.search(r"([0-9a-f]{64})", cgroup)
    return match.group(1) if match else ""


def _docker_host_ips() -> list[str]:
    if not os.path.exists("/var/run/docker.sock") or not shutil.which("docker"):
        return []
    cid = _container_id()
    if not cid:
        return []
    try:
        image = subprocess.check_output(
            ["docker", "inspect", "-f", "{{.Image}}", cid],
            text=True, stderr=subprocess.DEVNULL, timeout=20,
        ).strip()
        script = (
            "import os,socket,fcntl,struct\n"
            "ips=[]\n"
            "for name in sorted(os.listdir('/sys/class/net')):\n"
            "  if name=='lo' or name.startswith(('docker','br-','veth','virbr')): continue\n"
            "  s=socket.socket(socket.AF_INET, socket.SOCK_DGRAM)\n"
            "  try:\n"
            "    p=fcntl.ioctl(s.fileno(),0x8915,struct.pack('256s', name.encode()[:15]))\n"
            "    ips.append(socket.inet_ntoa(p[20:24]))\n"
            "  except OSError:\n"
            "    pass\n"
            "  finally:\n"
            "    s.close()\n"
            "print('\\n'.join(ips))\n"
        )
        text = subprocess.check_output(
            ["docker", "run", "--rm", "--network", "host", "--entrypoint", "python3", image, "-c", script],
            text=True, stderr=subprocess.STDOUT, timeout=90,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"[peer-ut] host-network address probe failed: {exc}", flush=True)
        return []
    return _text_ips(text)


_ADDR_CACHE: list[tuple[str, str]] | None = None


def address_sources() -> list[tuple[str, str]]:
    """Every IPv4 we can see, tagged with the namespace it lives in."""
    global _ADDR_CACHE
    if _ADDR_CACHE is not None:
        return _ADDR_CACHE
    found: list[tuple[str, str]] = []

    def add(addr: str, source: str) -> None:
        if addr and all(addr != old for old, _source in found):
            found.append((addr, source))

    for addr in _iface_ipv4s():
        add(addr, "local")
    for addr in _nsenter_ips():
        add(addr, "nsenter")
    if not any(_ipv4_ok(addr) for addr, _source in found):
        if not os.path.exists("/var/run/docker.sock"):
            print("[peer-ut] /var/run/docker.sock is not mounted; host LAN is hidden by the Docker bridge", flush=True)
        for addr in _docker_host_ips():
            add(addr, "docker-host")
    print(f"[peer-ut] addresses {found}", flush=True)
    _ADDR_CACHE = found
    return found


def pick_board_ip(sta_ip: str, mask: str) -> tuple[str, str]:
    """Address on the same subnet as the board, and where that address was found."""
    matches = [
        (addr, source)
        for addr, source in address_sources()
        if _ipv4_ok(addr) and _same_subnet(addr, sta_ip, mask)
    ]
    if not matches:
        return "", ""
    order = {"local": 0, "nsenter": 1, "docker-host": 2}
    matches.sort(key=lambda item: order.get(item[1], 9))
    return matches[0]


def parse_sta(mon: "SerialMonitor", since: int) -> tuple[str, str]:
    line = mon.find_since("mask:", since) or mon.find_since("sta ip:", since) or ""
    match = re.search(
        r"sta ip:\s*(\d+\.\d+\.\d+\.\d+)(?:,\s*mask:\s*(\d+\.\d+\.\d+\.\d+))?",
        line,
    )
    if not match:
        return "", ""
    return match.group(1), match.group(2) or "255.255.255.0"


def command_on_net(argv: list[str], source: str) -> list[str]:
    """Run argv in the namespace that owns the chosen harness address."""
    if source == "nsenter":
        return ["nsenter", "-t", "1", "-n", *argv]
    if source != "docker-host":
        return argv
    cid = _container_id()
    if not cid or not shutil.which("docker"):
        return argv
    try:
        image = subprocess.check_output(
            ["docker", "inspect", "-f", "{{.Image}}", cid],
            text=True, stderr=subprocess.DEVNULL, timeout=20,
        ).strip()
    except (OSError, subprocess.SubprocessError):
        return argv
    return [
        "docker", "run", "--rm", "--network", "host",
        "-v", "/builds:/builds",
        "-w", str(UT_DIR),
        "--entrypoint", argv[0],
        image,
        *argv[1:],
    ]


_TURN_KEY = ""


def ensure_turn(host_ip: str, source: str) -> None:
    global _TURN_KEY
    key = f"{source}:{host_ip}"
    if _TURN_KEY == key:
        return
    binary = shutil.which("turnserver") or "turnserver"
    argv = command_on_net([
        binary, "--no-daemon",
        "--listening-ip", "0.0.0.0",
        "--relay-ip", host_ip,
        "--listening-port", "3478",
        "--fingerprint", "--lt-cred-mech",
        "--user", "espuser:esppass",
        "--realm", "esp.local",
        "--no-cli", "--allow-loopback-peers",
    ], source)
    print(f"[peer-ut] coturn via {source} relay={host_ip}", flush=True)
    subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(0.4)
    _TURN_KEY = key


class SerialMonitor:
    def __init__(self, port: str, baud: int):
        self.port = port
        self.baud = baud
        self.ser = None
        self.lines: list[str] = []
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread = None

    def open(self):
        try:
            import serial
        except ImportError as exc:
            raise RuntimeError("pyserial required: pip install pyserial") from exc
        self.ser = serial.Serial(
            port=self.port,
            baudrate=self.baud,
            timeout=0.2,
            dsrdtr=False,
            rtscts=False,
        )
        try:
            self.ser.setDTR(False)
            self.ser.setRTS(False)
        except Exception:
            pass
        time.sleep(0.3)
        self.ser.write(b"\r\n")
        self.ser.flush()
        self._thread = threading.Thread(target=self._reader, daemon=True)
        self._thread.start()

    def close(self):
        self._stop.set()
        if self._thread:
            self._thread.join(timeout=2)
        if self.ser and self.ser.is_open:
            self.ser.close()

    def _reader(self):
        buf = b""
        while not self._stop.is_set():
            try:
                chunk = self.ser.read(512)
            except Exception:
                break
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", errors="replace").rstrip("\r")
                with self._lock:
                    self.lines.append(text)
                print(f"[ESP] {text}", flush=True)

    def send_cmd(self, cmd: str, echo: str | None = None):
        print(f"[CMD] {echo if echo is not None else cmd}", flush=True)
        self.ser.write((cmd + "\r\n").encode("utf-8"))
        self.ser.flush()

    def reset_board(self):
        """Pulse EN so the next case starts from a fresh boot."""
        print("[CMD] reset", flush=True)
        try:
            self.ser.setDTR(False)
            self.ser.setRTS(True)
            time.sleep(0.12)
            self.ser.setRTS(False)
            self.ser.setDTR(False)
        except Exception as exc:
            print(f"[CMD] reset failed: {exc}", flush=True)
        time.sleep(0.3)

    def mark(self) -> int:
        with self._lock:
            return len(self.lines)

    def find_since(self, pattern: str, since: int) -> str | None:
        with self._lock:
            for line in reversed(self.lines[since:]):
                if pattern in line:
                    return line
        return None

    def wait_for(self, pattern: str, timeout_s: float, since: int = 0) -> str | None:
        deadline = time.time() + timeout_s
        while time.time() < deadline:
            with self._lock:
                for line in self.lines[since:]:
                    if pattern in line:
                        return line
            time.sleep(0.1)
        return None

    def wait_console_ready(self, timeout_s: float, since: int) -> str | None:
        """Wait until the app console exists.

        A reset often glues the old ``esp>`` prompt onto the ROM banner
        (``esp> ESP-ROM:...``). That line is not a live console.
        """
        return self.wait_for("Returned from app_main()", timeout_s=timeout_s, since=since)

    def wait_for_any(self, patterns: list[str], timeout_s: float, since: int = 0) -> str | None:
        deadline = time.time() + timeout_s
        while time.time() < deadline:
            with self._lock:
                for line in self.lines[since:]:
                    for pattern in patterns:
                        if pattern in line:
                            return line
            time.sleep(0.1)
        return None


def connect_wifi(mon: SerialMonitor, ssid: str, password: str, timeout_s: float = 25) -> tuple[bool, str]:
    idx = mon.mark()
    if password:
        mon.send_cmd(f"wifi {ssid} {password}", echo=f"wifi {ssid} ***")
    else:
        mon.send_cmd(f"wifi {ssid}")
    line = mon.wait_for("sta ip:", timeout_s=timeout_s, since=idx)
    if not line:
        print("FAIL: ESP32 failed to connect Wi-Fi STA", file=sys.stderr)
        return False, "ESP32 failed to connect Wi-Fi STA"
    return True, "sta connected"


def run_local_case(mon: SerialMonitor, timeout_s: float = 120) -> tuple[bool, str]:
    idx = mon.mark()
    mon.send_cmd("ut_local")
    if mon.wait_for("[UT] PASS ut_local", timeout_s=timeout_s, since=idx):
        print("PASS: ut_local")
        return True, "ut_local"
    fail = mon.find_since("[UT] FAIL", idx)
    detail = fail or "ut_local did not pass"
    print(f"FAIL: {detail}", file=sys.stderr)
    return False, detail


def run_pc_case(
    mon: SerialMonitor,
    scenario: str,
    host_ip: str,
    http_port: int,
    drop_hs_ms: int,
    quiet_ms: int,
    recv_tmo_ms: int,
    turn_host: str,
    browser_turn_tcp: bool,
    net_source: str = "local",
) -> tuple[bool, str]:
    cmd = command_on_net([
        shutil.which("node") or "node",
        str(HARNESS),
        "--scenario",
        scenario,
        "--host",
        host_ip,
        "--port",
        str(http_port),
        "--turn-host",
        turn_host,
        "--drop-hs-ms",
        str(drop_hs_ms),
        "--quiet-ms",
        str(quiet_ms),
        "--recv-timeout-ms",
        str(recv_tmo_ms),
    ], net_source)
    if browser_turn_tcp:
        cmd.append("--browser-turn-tcp")

    print(f"[peer-ut] harness {host_ip}:{http_port} via {net_source}", flush=True)
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, cwd=str(UT_DIR))
    signaling_url = None
    result_obj = None

    def read_harness():
        nonlocal signaling_url, result_obj
        for line in proc.stdout:
            line = line.strip()
            if not line:
                continue
            print(f"[JS] {line}", flush=True)
            try:
                obj = json.loads(line)
                if obj.get("type") == "ready":
                    signaling_url = obj.get("signaling_url")
                elif obj.get("type") == "result":
                    result_obj = obj
            except Exception:
                pass

    t = threading.Thread(target=read_harness, daemon=True)
    t.start()
    try:
        deadline = time.time() + 25
        while signaling_url is None and time.time() < deadline:
            if proc.poll() is not None:
                break
            time.sleep(0.1)

        if not signaling_url:
            detail = f"harness failed to start (scenario={scenario})"
            print(f"FAIL: {detail}", file=sys.stderr)
            return False, detail

        idx = mon.mark()
        mon.send_cmd(f"ut_pc {signaling_url}")

        try:
            proc.wait(timeout=max(90, drop_hs_ms / 1000.0 + 60))
        except subprocess.TimeoutExpired:
            detail = f"harness timeout scenario={scenario} drop_hs_ms={drop_hs_ms}"
            print(f"FAIL: {detail}", file=sys.stderr)
            return False, detail
        t.join(timeout=5)
        esp_pass = mon.wait_for("[UT] PASS ut_pc", timeout_s=15, since=idx)

        if proc.returncode != 0 or not result_obj or not result_obj.get("ok") or not esp_pass:
            err = ""
            if result_obj and result_obj.get("error"):
                err = str(result_obj.get("error")).splitlines()[0][:240]
            fail_line = mon.find_since("[UT] FAIL", idx)
            detail = fail_line or err or (
                f"scenario={scenario} drop_hs_ms={drop_hs_ms} rc={proc.returncode} esp_pass={bool(esp_pass)}"
            )
            print(f"FAIL: {detail}", file=sys.stderr)
            return False, detail
        detail = f"scenario={scenario} drop_hs_ms={drop_hs_ms}"
        print(f"PASS: {detail} result={json.dumps(result_obj)}")
        return True, detail
    finally:
        if proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=5)
            except Exception:
                pass
        t.join(timeout=2)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("-port", required=True, help="ESP32 serial port (e.g. /dev/ttyUSB0)")
    ap.add_argument("-baud", type=int, default=115200)
    ap.add_argument("-wifi_ssid", default="")
    ap.add_argument("-wifi_psw", default="")
    ap.add_argument("-host", default="", help="PC LAN IP reachable by ESP32 (auto-detected if empty)")
    ap.add_argument("-turn_host", default="", help="Coturn host IP (defaults to -host)")
    ap.add_argument("-http_port", type=int, default=8080)
    ap.add_argument("-mode", choices=["all", "local", "pc"], default="all")
    ap.add_argument("-suite", choices=["basic", "all"], default="basic",
                    help="basic = local + retrans(4500) + controlling + stun + turn-udp + turn-tcp + sctp-drop + nack + twcc + remb")
    ap.add_argument("-scenarios", default="", help="Comma-separated PC scenarios override")
    ap.add_argument("-drop_hs_ms", default="4500", help="Comma-separated ClientHello drop ms for retrans scenario (e.g. 1500,4500,13800)")
    ap.add_argument("-quiet_ms", type=int, default=1500)
    ap.add_argument("-recv_timeout_ms", type=int, default=100)
    ap.add_argument("--browser-turn-tcp", action="store_true")
    args = ap.parse_args()

    mon = SerialMonitor(args.port, args.baud)
    mon.open()
    try:
        # Wait for ESP32 boot & console REPL ready (opening serial may reset the chip).
        mon.wait_for("Type 'help'", timeout_s=8)
        time.sleep(0.2)
        mon.send_cmd("stop")
        time.sleep(0.3)

        if args.mode in ("all", "local"):
            ok, _detail = run_local_case(mon, timeout_s=120)
            if not ok:
                return 1

        if args.mode in ("all", "pc"):
            if args.wifi_ssid:
                ok, _detail = connect_wifi(mon, args.wifi_ssid, args.wifi_psw)
                if not ok:
                    return 1
            host_ip = args.host or detect_lan_ip()
            turn_host = args.turn_host or host_ip

            if args.scenarios:
                scenarios = [s.strip() for s in args.scenarios.split(",") if s.strip()]
            elif args.suite == "all":
                scenarios = BASIC_PC_SCENARIOS + ["turns"]
            else:
                scenarios = list(BASIC_PC_SCENARIOS)

            for sc in scenarios:
                if sc == "retrans":
                    drops = [int(x.strip()) for x in args.drop_hs_ms.split(",")]
                elif sc == "controlling":
                    drops = [1500]
                else:
                    drops = [0]
                for drop_ms in drops:
                    ok, _detail = run_pc_case(
                        mon,
                        sc,
                        host_ip,
                        args.http_port,
                        drop_ms,
                        args.quiet_ms,
                        args.recv_timeout_ms,
                        turn_host,
                        args.browser_turn_tcp,
                    )
                    if not ok:
                        return 1
        return 0
    finally:
        mon.close()


if __name__ == "__main__":
    sys.exit(main())
