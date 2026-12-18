#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
# SPDX-License-Identifier: Apache-2.0

"""Install host dependencies for the esp_peer unit-test harness.

Installs pyserial, Node.js 18+ (when missing), the ut/ npm modules and
Chromium, browser shared libraries, and a local coturn (espuser:esppass).
Writes ut/.host_env so the caller can pick up PATH and the LAN address.
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import socket
import subprocess
import sys
import tarfile
import time
import urllib.request
from pathlib import Path

UT_DIR = Path(__file__).resolve().parent
CACHE_DIR = UT_DIR / ".cache"
HOST_ENV = UT_DIR / ".host_env"
NODE_VERSION = "20.18.1"
TURN_USER = "espuser:esppass"
BROWSER_PACKAGES = [
    "ca-certificates",
    "xz-utils",
    "libnss3",
    "libnspr4",
    "libatk1.0-0",
    "libatk-bridge2.0-0",
    "libcups2",
    "libdrm2",
    "libxkbcommon0",
    "libxcomposite1",
    "libxdamage1",
    "libxfixes3",
    "libxrandr2",
    "libgbm1",
    "libpango-1.0-0",
    "libcairo2",
    "libasound2",
    "libasound2t64",
    "fonts-liberation",
    "coturn",
]
SYSTEM_CHROME = [
    "/usr/bin/google-chrome-stable",
    "/usr/bin/google-chrome",
    "/usr/bin/chromium",
    "/usr/bin/chromium-browser",
]


def host_is_x64() -> bool:
    return platform.machine() in ("x86_64", "amd64")


def log(msg: str) -> None:
    print(f"[peer-ut prepare] {msg}", flush=True)


class timed:
    """Print BEGIN/END and elapsed seconds for one setup step."""

    def __init__(self, label: str) -> None:
        self.label = label
        self.start = 0.0

    def __enter__(self) -> "timed":
        self.start = time.perf_counter()
        log(f"BEGIN {self.label}")
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        elapsed = time.perf_counter() - self.start
        status = "ok" if exc_type is None else "fail"
        log(f"END {self.label} {status} elapsed={elapsed:.1f}s")


def is_root() -> bool:
    return hasattr(os, "geteuid") and os.geteuid() == 0


def detect_lan_ip() -> str:
    """Address the board can open. Skip Docker bridge addresses such as 172.17.0.2."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("esp_peer_ut_runner", UT_DIR / "test.py")
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {UT_DIR / 'test.py'}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    chosen = module.detect_lan_ip()
    log(f"harness address {chosen}")
    if chosen.startswith("172.17.") or chosen.startswith("172.18.") or chosen == "127.0.0.1":
        log("WARNING harness address is not a lab LAN IP; set UT_HOST_IP")
    return chosen


def udp_busy(port: int) -> bool:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.bind(("0.0.0.0", port))
    except OSError:
        return True
    finally:
        sock.close()
    return False


def apt_install(packages: list[str]) -> None:
    if not is_root() or not shutil.which("apt-get"):
        log("skip apt (not root or apt-get missing)")
        return
    env = {**os.environ, "DEBIAN_FRONTEND": "noninteractive"}
    with timed("apt-get update"):
        subprocess.check_call(["apt-get", "update"], env=env)
    for pkg in packages:
        with timed(f"apt-get install {pkg}"):
            subprocess.call(["apt-get", "install", "-y", pkg], env=env)


def pip_install(package: str) -> None:
    cmd = [sys.executable, "-m", "pip", "install", package]
    if subprocess.call(cmd) == 0:
        return
    subprocess.check_call(cmd + ["--break-system-packages"])


def node_major(binary: str) -> int:
    try:
        out = subprocess.check_output([binary, "--version"], text=True, stderr=subprocess.DEVNULL).strip()
    except (OSError, subprocess.CalledProcessError):
        return 0
    try:
        return int(out.lstrip("v").split(".", 1)[0])
    except ValueError:
        return 0


def ensure_node() -> Path | None:
    """Return a bin directory to prepend, or None when system Node is usable."""
    cached = CACHE_DIR / "node" / "bin" / "node"
    if cached.exists() and node_major(str(cached)) >= 18:
        log(f"use cached node {cached}")
        return cached.parent
    system = shutil.which("node")
    if system and node_major(system) >= 18:
        log(f"use system node {system}")
        return None

    machine = {"x86_64": "x64", "aarch64": "arm64"}.get(platform.machine(), platform.machine())
    name = f"node-v{NODE_VERSION}-linux-{machine}"
    url = f"https://nodejs.org/dist/v{NODE_VERSION}/{name}.tar.xz"
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    tar_path = CACHE_DIR / f"{name}.tar.xz"
    req = urllib.request.Request(url, headers={"User-Agent": "esp-peer-ut-prepare"})
    with timed(f"download {url}"):
        with urllib.request.urlopen(req, timeout=180) as resp, tar_path.open("wb") as out:
            shutil.copyfileobj(resp, out)
    extract_root = CACHE_DIR / "node-extract"
    if extract_root.exists():
        shutil.rmtree(extract_root)
    extract_root.mkdir(parents=True)
    with tarfile.open(tar_path, "r:xz") as tar:
        tar.extractall(extract_root)
    src = extract_root / name
    dest = CACHE_DIR / "node"
    if dest.exists():
        shutil.rmtree(dest)
    src.rename(dest)
    if not (dest / "bin" / "node").exists():
        raise SystemExit(f"node install failed: {dest}/bin/node missing")
    log(f"installed node {NODE_VERSION} to {dest}")
    return dest / "bin"


def find_chrome(cache_dir: Path) -> str | None:
    env_path = os.environ.get("PUPPETEER_EXECUTABLE_PATH", "")
    if env_path and os.path.exists(env_path):
        return env_path
    for cand in SYSTEM_CHROME:
        if os.path.exists(cand):
            return cand
    # Puppeteer's Chrome for Testing build is linux-x64 only.
    if not host_is_x64():
        return None
    chrome_root = cache_dir / "chrome"
    if not chrome_root.exists():
        return None
    versions = sorted([p for p in chrome_root.iterdir() if p.name.startswith("linux-")], reverse=True)
    for ver in versions:
        for cand in (ver / "chrome-linux64" / "chrome", ver / "chrome-linux" / "chrome"):
            if cand.exists():
                return str(cand)
    for cand in chrome_root.rglob("chrome"):
        if cand.is_file() and os.access(cand, os.X_OK):
            return str(cand)
    return None


def check_chrome(chrome: str) -> bool:
    for headless in ("--headless=new", "--headless"):
        try:
            proc = subprocess.run(
                [chrome, headless, "--no-sandbox", "--disable-gpu", "--dump-dom", "about:blank"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=90,
                check=False,
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            log(f"chrome launch failed: {exc}")
            return False
        if proc.returncode == 0:
            return True
        log(f"chrome {headless} rc={proc.returncode}: {(proc.stdout or '')[-400:]}")
    return False


def npm_install(bin_dir: Path | None, cache_dir: Path, system_chrome: str | None) -> str:
    env = os.environ.copy()
    if bin_dir is not None:
        env["PATH"] = str(bin_dir) + os.pathsep + env.get("PATH", "")
    env["PUPPETEER_CACHE_DIR"] = str(cache_dir)
    if system_chrome:
        env["PUPPETEER_SKIP_DOWNLOAD"] = "1"
        env["PUPPETEER_EXECUTABLE_PATH"] = system_chrome
    else:
        env.pop("PUPPETEER_SKIP_DOWNLOAD", None)
    with timed("npm install"):
        subprocess.check_call(["npm", "install", "--no-fund", "--no-audit"], cwd=str(UT_DIR), env=env)
    chrome = system_chrome or find_chrome(cache_dir)
    if not chrome:
        raise SystemExit("Chromium not found after npm install; set PUPPETEER_EXECUTABLE_PATH")
    return chrome


def start_coturn(lan_ip: str) -> None:
    if udp_busy(3478):
        log("UDP 3478 already in use; leave existing coturn")
        return
    binary = shutil.which("turnserver")
    if not binary:
        raise SystemExit("turnserver not found. Install coturn or run with an existing STUN/TURN on UDP 3478.")
    log_path = CACHE_DIR / "turn.log"
    conf_path = CACHE_DIR / "turnserver.conf"
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    conf_path.write_text(
        "\n".join([
            "listening-port=3478",
            "listening-ip=0.0.0.0",
            f"relay-ip={lan_ip}",
            "fingerprint",
            "lt-cred-mech",
            f"user={TURN_USER}",
            "realm=esp.local",
            "no-cli",
            "allow-loopback-peers",
            "simple-log",
            f"log-file={log_path}",
            "",
        ]),
        encoding="utf-8",
    )
    log(f"start coturn relay-ip={lan_ip}")
    subprocess.Popen(
        [binary, "-c", str(conf_path)],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
    )
    for _ in range(20):
        if udp_busy(3478):
            log("coturn is listening on UDP 3478")
            return
        time.sleep(0.25)
    tail = ""
    if log_path.exists():
        tail = log_path.read_text(encoding="utf-8", errors="replace")[-800:]
    raise SystemExit(f"coturn did not open UDP 3478\n{tail}")


def write_host_env(bin_dir: Path | None, chrome: str, cache_dir: Path, lan_ip: str) -> None:
    path = os.environ.get("PATH", "")
    if bin_dir is not None:
        path = str(bin_dir) + os.pathsep + path
    lines = [
        f"PATH={path}",
        f"PUPPETEER_EXECUTABLE_PATH={chrome}",
        f"PUPPETEER_CACHE_DIR={cache_dir}",
        f"UT_HOST_IP={lan_ip}",
        f"UT_TURN_HOST={lan_ip}",
    ]
    HOST_ENV.write_text("\n".join(lines) + "\n", encoding="utf-8")
    log(f"wrote {HOST_ENV}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Install esp_peer UT host dependencies")
    ap.add_argument("--skip-turn", action="store_true", help="Do not start coturn")
    args = ap.parse_args()

    with timed("apt packages"):
        apt_install(BROWSER_PACKAGES)
    with timed("pip pyserial"):
        pip_install("pyserial")
    with timed("node"):
        bin_dir = ensure_node()
    if bin_dir is not None:
        os.environ["PATH"] = str(bin_dir) + os.pathsep + os.environ.get("PATH", "")

    cache_dir = CACHE_DIR / "puppeteer"
    cache_dir.mkdir(parents=True, exist_ok=True)
    preset_chrome = os.environ.get("PUPPETEER_EXECUTABLE_PATH", "")
    system_chrome = preset_chrome if preset_chrome and os.path.exists(preset_chrome) else None
    if system_chrome is None and not host_is_x64():
        log(f"{platform.machine()} has no Puppeteer Chrome build; installing distro chromium")
        apt_install(["chromium", "chromium-browser"])
    if system_chrome is None:
        for cand in SYSTEM_CHROME:
            if os.path.exists(cand):
                system_chrome = cand
                break
    with timed("npm and chrome"):
        chrome = npm_install(bin_dir, cache_dir, system_chrome)
    with timed("chrome launch"):
        launched = check_chrome(chrome)
    if not launched and not host_is_x64():
        log("bundled Chrome cannot run on this CPU; switching to distro chromium")
        apt_install(["chromium", "chromium-browser"])
        for cand in SYSTEM_CHROME:
            if os.path.exists(cand):
                chrome = cand
                break
        with timed("chrome launch retry"):
            launched = check_chrome(chrome)
    elif not launched and is_root():
        log("chrome failed to launch; retrying after library install")
        with timed("apt packages retry"):
            apt_install(BROWSER_PACKAGES)
        with timed("chrome launch retry"):
            launched = check_chrome(chrome)
    if not launched:
        raise SystemExit(f"chrome failed to launch: {chrome}")

    lan_ip = detect_lan_ip()
    # Coturn is started after the board reports its STA subnet. Binding it
    # now would pin the relay to the Docker bridge.
    if args.skip_turn:
        log("coturn skipped")
    elif not lan_ip:
        log("coturn deferred until the board LAN is known")
    else:
        with timed("coturn"):
            start_coturn(lan_ip)
    write_host_env(bin_dir, chrome, cache_dir, lan_ip or "0.0.0.0")
    log(f"ready host={lan_ip} chrome={chrome}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
