#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
# SPDX-License-Identifier: Apache-2.0

"""Run the esp_peer unit-test suite one case at a time.

Direct:
  python3 pytest_peer_ut.py -port /dev/ttyUSB0

CI (pytest-embedded flashes the board, then this module runs the cases):
  pytest test_apps --target esp32s3 -m esp32s3

Wi-Fi credentials come from -wifi_ssid/-wifi_psw or CI_WIFI_SSID/CI_WIFI_PASSWORD.
prepare.py installs Node, Chromium, and coturn before any case runs.
On failure a Markdown report lists each failed case and a link to its log.
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import subprocess
import sys
import threading
import traceback
from contextlib import contextmanager
from pathlib import Path
from urllib.parse import quote

try:
    import pytest
except ImportError:  # direct local runs do not need pytest
    pytest = None

APP_DIR = Path(__file__).resolve().parent
UT_DIR = APP_DIR / "ut"
PREPARE_PY = UT_DIR / "prepare.py"
HOST_ENV = UT_DIR / ".host_env"
PEER_DIR = APP_DIR.parent


def load_host_env() -> None:
    if not HOST_ENV.exists():
        return
    for line in HOST_ENV.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        os.environ[key] = value


def load_runner():
    name = "esp_peer_ut_runner"
    cached = sys.modules.get(name)
    if cached is not None:
        return cached
    spec = importlib.util.spec_from_file_location(name, UT_DIR / "test.py")
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {UT_DIR / 'test.py'}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def call_prepare(skip_turn: bool = False) -> None:
    cmd = [sys.executable, str(PREPARE_PY)]
    if skip_turn:
        cmd.append("--skip-turn")
    subprocess.check_call(cmd)
    load_host_env()


class _Tee:
    def __init__(self, *streams):
        self.streams = streams
        self._lock = threading.Lock()

    def write(self, data):
        with self._lock:
            for stream in self.streams:
                stream.write(data)
                stream.flush()
        return len(data)

    def flush(self):
        with self._lock:
            for stream in self.streams:
                stream.flush()


@contextmanager
def tee_output(path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    handle = path.open("w", encoding="utf-8", errors="replace")
    old_out, old_err = sys.stdout, sys.stderr
    sys.stdout = _Tee(old_out, handle)
    sys.stderr = _Tee(old_err, handle)
    try:
        yield
    finally:
        sys.stdout = old_out
        sys.stderr = old_err
        handle.close()


def project_root() -> Path:
    env = os.environ.get("CI_PROJECT_DIR")
    if env:
        return Path(env)
    return Path.cwd()


def project_rel(path: Path) -> str:
    try:
        return path.resolve().relative_to(project_root().resolve()).as_posix()
    except ValueError:
        return path.as_posix()


def artifact_url(rel: str) -> str:
    project = os.environ.get("CI_PROJECT_URL", "").rstrip("/")
    job_id = os.environ.get("CI_JOB_ID", "")
    if project and job_id and rel:
        return f"{project}/-/jobs/{job_id}/artifacts/file/{quote(rel, safe='/')}"
    return rel


def log_dir() -> Path:
    target = os.environ.get("IDF_TARGET", "local")
    slug = os.environ.get("IDF_VER_SLUG", "dev")
    return PEER_DIR / "ci_logs" / f"{target}_{slug}"


def meta() -> dict:
    return {
        "target": os.environ.get("IDF_TARGET", "local"),
        "idf": os.environ.get("IDF_VER_NAME") or os.environ.get("IDF_VER_SLUG", "dev"),
        "idf_slug": os.environ.get("IDF_VER_SLUG", "dev"),
        "job_url": os.environ.get("CI_JOB_URL", ""),
    }


def render_failure_report(info: dict, cases: list[dict]) -> str:
    failed = [case for case in cases if not case.get("ok")]
    lines = [
        "# esp_peer UT failure report",
        "",
        f"- Target: `{info.get('target', '')}`",
        f"- IDF: `{info.get('idf', '')}`",
        f"- Job: {info.get('job_url') or 'local'}",
        "",
        f"Failed {len(failed)} of {len(cases)} case(s).",
        "",
        "| Case | Result | Detail | Log |",
        "| --- | --- | --- | --- |",
    ]
    for case in failed:
        detail = str(case.get("detail", "")).replace("|", "\\|").replace("\n", " ")
        link = case.get("log_url") or case.get("log") or ""
        lines.append(f"| {case.get('name', '')} | FAIL | {detail} | [log]({link}) |")
    if info.get("error"):
        lines.extend(["", f"Setup error: {info['error']}"])
    return "\n".join(lines) + "\n"


def write_results(cases: list[dict], ok: bool, error: str = "") -> Path:
    info = meta()
    info["ok"] = ok
    info["cases"] = cases
    if error:
        info["error"] = error
    out_dir = log_dir()
    out_dir.mkdir(parents=True, exist_ok=True)
    result_path = out_dir / "ut-results.json"
    result_path.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    report_path = out_dir / "ut-report.md"
    if ok:
        if report_path.exists():
            report_path.unlink()
        print(f"[peer-ut] PASS {len(cases)} case(s) target={info['target']} idf={info['idf']}")
    else:
        text = render_failure_report(info, cases)
        report_path.write_text(text, encoding="utf-8")
        print(text, flush=True)
        print(f"[peer-ut] wrote {report_path}", flush=True)
    return result_path


def case_plan(mode: str, scenarios: list[str], drops: list[int]) -> list[tuple[str, str, int]]:
    plan: list[tuple[str, str, int]] = []
    if mode in ("all", "local"):
        plan.append(("local", "local", 0))
    if mode in ("all", "pc"):
        for scenario in scenarios:
            if scenario == "retrans":
                for drop in drops:
                    plan.append((f"retrans_{drop}", "retrans", drop))
            elif scenario == "controlling":
                plan.append(("controlling", "controlling", 1500))
            else:
                plan.append((scenario, scenario, 0))
    return plan


def run_one(runner, mon, name: str, scenario: str, drop_ms: int, cfg) -> tuple[bool, str]:
    since = mon.mark()
    mon.reset_board()
    if not mon.wait_console_ready(timeout_s=30, since=since):
        return False, "console not ready after reset"
    mon.send_cmd("stop")
    if scenario == "local":
        return runner.run_local_case(mon)
    wifi_since = mon.mark()
    ok, detail = runner.connect_wifi(mon, cfg.ssid, cfg.password)
    if not ok:
        return ok, detail
    sta_ip, mask = runner.parse_sta(mon, wifi_since)
    host_ip, source = runner.pick_board_ip(sta_ip, mask) if sta_ip else ("", "")
    if not host_ip:
        seen = runner.address_sources()
        return False, f"no runner address on board LAN {sta_ip}/{mask}; saw {seen}"
    print(f"[peer-ut] board {sta_ip}/{mask} harness {host_ip} via {source}", flush=True)
    runner.ensure_turn(host_ip, source)
    return runner.run_pc_case(
        mon,
        scenario,
        host_ip,
        cfg.http_port,
        drop_ms,
        cfg.quiet_ms,
        cfg.recv_timeout_ms,
        host_ip,
        cfg.browser_turn_tcp,
        source,
    )


def execute_suite(cfg) -> int:
    load_host_env()
    runner = load_runner()
    if not cfg.host:
        cfg.host = runner.detect_lan_ip()
    if not cfg.turn_host or not runner._ipv4_ok(cfg.turn_host):
        cfg.turn_host = cfg.host

    plan = case_plan(cfg.mode, cfg.scenarios, cfg.drops)
    cases: list[dict] = []
    if cfg.mode in ("all", "pc") and not cfg.ssid:
        cases.append({
            "name": "setup",
            "ok": False,
            "detail": "CI_WIFI_SSID / -wifi_ssid is empty",
            "log": "",
            "log_url": os.environ.get("CI_JOB_URL", ""),
        })
        write_results(cases, ok=False, error="missing Wi-Fi SSID")
        return 1

    mon = runner.SerialMonitor(cfg.port, cfg.baud)
    try:
        mon.open()
    except Exception as exc:
        cases.append({
            "name": "setup",
            "ok": False,
            "detail": str(exc),
            "log": "",
            "log_url": os.environ.get("CI_JOB_URL", ""),
        })
        write_results(cases, ok=False, error=str(exc))
        return 1

    try:
        for index, (name, scenario, drop_ms) in enumerate(plan):
            cfg.http_port = 8080 + index
            log_path = log_dir() / f"{name}.log"
            ok = False
            detail = "not run"
            with tee_output(log_path):
                try:
                    print(f"[peer-ut] case {name} scenario={scenario} drop_hs_ms={drop_ms}", flush=True)
                    ok, detail = run_one(runner, mon, name, scenario, drop_ms, cfg)
                except Exception:
                    traceback.print_exc()
                    ok = False
                    detail = traceback.format_exc().strip().splitlines()[-1]
            rel = project_rel(log_path)
            cases.append({
                "name": name,
                "ok": ok,
                "detail": detail,
                "log": rel,
                "log_url": artifact_url(rel),
            })
            print(f"[peer-ut] {name}: {'PASS' if ok else 'FAIL'} {detail}", flush=True)
    finally:
        mon.close()

    failed = any(not case["ok"] for case in cases)
    write_results(cases, ok=not failed)
    return 1 if failed else 0


def wifi_from_env(ssid: str, password: str) -> tuple[str, str]:
    ssid = ssid or os.environ.get("CI_WIFI_SSID", "")
    password = password or os.environ.get("CI_WIFI_PASSWORD", "")
    return ssid, password


def dut_port(dut) -> str:
    serial_obj = getattr(dut, "serial", None)
    if serial_obj is None:
        raise RuntimeError("pytest-embedded dut has no serial port")
    port = getattr(serial_obj, "port", None)
    proc = getattr(serial_obj, "proc", None)
    if not port and proc is not None:
        port = getattr(proc, "port", None)
    if not port:
        raise RuntimeError("cannot resolve dut serial port")
    closer = getattr(serial_obj, "close", None)
    try:
        if callable(closer):
            closer()
        elif proc is not None and hasattr(proc, "close"):
            proc.close()
    except Exception as exc:
        print(f"[peer-ut] closing dut serial: {exc}", flush=True)
    return str(port)


def _run_with_dut(dut) -> None:
    if pytest is None:
        raise RuntimeError("pytest is not installed")
    port = dut_port(dut)
    ssid, password = wifi_from_env("", "")
    runner = load_runner()
    cfg = argparse.Namespace(
        port=port,
        baud=int(os.environ.get("ESPBAUD", "115200")),
        ssid=ssid,
        password=password,
        host=os.environ.get("UT_HOST_IP", ""),
        turn_host=os.environ.get("UT_TURN_HOST", ""),
        mode="all",
        scenarios=list(runner.BASIC_PC_SCENARIOS),
        drops=[4500],
        quiet_ms=1500,
        recv_timeout_ms=100,
        browser_turn_tcp=False,
        http_port=8080,
    )
    rc = execute_suite(cfg)
    if rc != 0:
        report = log_dir() / "ut-report.md"
        text = report.read_text(encoding="utf-8") if report.exists() else "esp_peer UT failed"
        pytest.fail(text)


if pytest is not None:
    @pytest.fixture(scope="session", autouse=True)
    def _prepare_peer_ut_host():
        call_prepare()
        if os.environ.get("CI") and not os.environ.get("CI_WIFI_SSID"):
            pytest.fail("CI_WIFI_SSID is not set")
        yield

    @pytest.mark.esp32s3
    def test_peer_ut_esp32s3(dut):
        _run_with_dut(dut)

    @pytest.mark.esp32s31
    def test_peer_ut_esp32s31(dut):
        _run_with_dut(dut)


def main(argv: list[str] | None = None) -> int:
    runner = load_runner()
    ap = argparse.ArgumentParser(description="Run esp_peer UT cases one by one")
    ap.add_argument("-port", required=True, help="ESP32 serial port")
    ap.add_argument("-baud", type=int, default=115200)
    ap.add_argument("-wifi_ssid", default="")
    ap.add_argument("-wifi_psw", default="")
    ap.add_argument("-host", default="")
    ap.add_argument("-turn_host", default="")
    ap.add_argument("-mode", choices=["all", "local", "pc"], default="all")
    ap.add_argument("-scenarios", default="", help="Comma-separated PC scenarios")
    ap.add_argument("-drop_hs_ms", default="4500")
    ap.add_argument("-quiet_ms", type=int, default=1500)
    ap.add_argument("-recv_timeout_ms", type=int, default=100)
    ap.add_argument("--browser-turn-tcp", action="store_true")
    ap.add_argument("--skip-prepare", action="store_true")
    args = ap.parse_args(argv)

    if not args.skip_prepare:
        call_prepare(skip_turn=args.mode == "local")
    else:
        load_host_env()

    ssid, password = wifi_from_env(args.wifi_ssid, args.wifi_psw)
    if args.scenarios:
        scenarios = [item.strip() for item in args.scenarios.split(",") if item.strip()]
    else:
        scenarios = list(runner.BASIC_PC_SCENARIOS)
    drops = [int(item.strip()) for item in args.drop_hs_ms.split(",") if item.strip()]
    cfg = argparse.Namespace(
        port=args.port,
        baud=args.baud,
        ssid=ssid,
        password=password,
        host=args.host,
        turn_host=args.turn_host,
        mode=args.mode,
        scenarios=scenarios,
        drops=drops,
        quiet_ms=args.quiet_ms,
        recv_timeout_ms=args.recv_timeout_ms,
        browser_turn_tcp=args.browser_turn_tcp,
        http_port=8080,
    )
    return execute_suite(cfg)


if __name__ == "__main__":
    sys.exit(main())
