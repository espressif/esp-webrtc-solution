#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
# SPDX-License-Identifier: Apache-2.0

"""Combine per-target ut-results.json files into one failure report.

Exits 0 when every expected target passed. On failure writes
components/esp_peer/ci_logs/ut-report.md and exits 1. Each failed case
keeps the log URL recorded by the test job.
"""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path

EXPECTED = (
    ("esp32s3", "v55", "v5.5"),
    ("esp32s3", "v61", "v6.1"),
    ("esp32s31", "v61", "v6.1"),
)


def log_root() -> Path:
    project = Path(os.environ.get("CI_PROJECT_DIR", Path.cwd()))
    candidate = project / "components" / "esp_peer" / "ci_logs"
    if candidate.exists():
        return candidate
    here = Path(__file__).resolve().parents[2] / "ci_logs"
    return here


def _md(text: str) -> str:
    return str(text).replace("|", "\\|").replace("\n", " ")


def render_target(data: dict) -> str:
    target = data.get("target", "unknown")
    idf = data.get("idf", "")
    ok = bool(data.get("ok"))
    title = f"## {target} / {idf} — {'PASS' if ok else 'FAIL'}"
    lines = [title, ""]
    job = data.get("job_url") or ""
    if job:
        lines.append(f"Job: {job}")
        lines.append("")
    if data.get("error") and not data.get("cases"):
        lines.append(f"Test job did not finish: {data['error']}")
        if job:
            lines.append(f"Log: {job}")
        lines.append("")
        return "\n".join(lines)

    failed = [case for case in data.get("cases") or [] if not case.get("ok")]
    if ok:
        lines.append(f"All {len(data.get('cases') or [])} case(s) passed.")
        lines.append("")
        return "\n".join(lines)

    lines.append(f"Failed {len(failed)} of {len(data.get('cases') or [])} case(s).")
    lines.append("")
    lines.append("| Case | Result | Detail | Log |")
    lines.append("| --- | --- | --- | --- |")
    for case in failed:
        link = case.get("log_url") or case.get("log") or ""
        lines.append(
            f"| {case.get('name', '')} | FAIL | {_md(case.get('detail', ''))} | [log]({link}) |"
        )
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    root = log_root()
    sections: list[str] = []
    failed = False
    for target, slug, name in EXPECTED:
        path = root / f"{target}_{slug}" / "ut-results.json"
        if not path.exists():
            failed = True
            sections.append(
                f"## {target} / {name} — FAIL\n\nNo results file (`{path}`).\n"
            )
            continue
        data = json.loads(path.read_text(encoding="utf-8"))
        if not data.get("ok"):
            failed = True
        sections.append(render_target(data))

    if not failed:
        print("[peer-ut] PASS esp32s3 v5.5, esp32s3 v6.1, esp32s31 v6.1")
        return 0

    text = "# esp_peer UT failure report\n\n" + "\n".join(sections)
    root.mkdir(parents=True, exist_ok=True)
    out = root / "ut-report.md"
    out.write_text(text, encoding="utf-8")
    print(text)
    print(f"[peer-ut] wrote {out}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
