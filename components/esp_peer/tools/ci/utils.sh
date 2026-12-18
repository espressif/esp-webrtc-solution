#!/usr/bin/env bash
# Build and run the esp_peer hardware unit test.
# Layout follows esp-efc-codec/tools/ci/utils.sh, without board-manager codegen.

set -euo pipefail

function peer_log() { printf '[peer-ut] %s\n' "$*"; }
function peer_die() { printf '[peer-ut] ERROR: %s\n' "$*" >&2; exit 1; }

# Log wall time for one command. Prints even when the command fails.
function peer_time() {
  local label="$1"
  shift
  local start rc
  start=$(date +%s)
  peer_log "BEGIN ${label}"
  set +e
  "$@"
  rc=$?
  set -e
  peer_log "END ${label} rc=${rc} elapsed=$(( $(date +%s) - start ))s"
  return "${rc}"
}

function peer_component_dir() {
  cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd
}

function peer_test_app_dir() {
  printf '%s/test_apps\n' "$(peer_component_dir)"
}

# BUILD_TARGET may end with _preview (esp32s31_preview -> idf.py --preview, IDF_TARGET=esp32s31).
function peer_resolve_target() {
  local name="${BUILD_TARGET:-${IDF_TARGET:-}}"
  [[ -n "${name}" ]] || peer_die "BUILD_TARGET or IDF_TARGET is not set"

  if [[ "${name}" == *_preview ]]; then
    export BUILD_TARGET="${name}"
    export IDF_TARGET="${name%_preview}"
    export IDF_PREVIEW=1
  else
    export BUILD_TARGET="${name}"
    export IDF_TARGET="${name}"
    export IDF_PREVIEW=0
  fi
  export IDF_VER_SLUG="${IDF_VER_SLUG:-local}"
  export IDF_VER_NAME="${IDF_VER_NAME:-${IDF_VER_SLUG}}"
}

# GitLab does not run the image entrypoint, so esp-env images (no IDF tree)
# cannot see idf.py. Build jobs use espressif/idf, where IDF lives in /opt/esp/idf.
function peer_setup_idf() {
  local candidate
  if [[ -z "${IDF_PATH:-}" || ! -f "${IDF_PATH}/export.sh" ]]; then
    for candidate in /opt/esp/idf /root/.espressif/esp-idf; do
      if [[ -f "${candidate}/export.sh" ]]; then
        export IDF_PATH="${candidate}"
        break
      fi
    done
  fi
  if [[ -n "${IDF_PATH:-}" && -f "${IDF_PATH}/export.sh" ]]; then
    set +u
    peer_time "idf_export" source "${IDF_PATH}/export.sh"
    set -u
  fi
  if ! command -v idf.py >/dev/null 2>&1; then
    peer_die "idf.py not found (IDF_PATH=${IDF_PATH:-unset})"
  fi
}

function peer_idf() {
  peer_resolve_target
  if [[ "${IDF_PREVIEW}" == "1" ]]; then
    idf.py --preview "$@"
  else
    idf.py "$@"
  fi
}

function peer_build_dir_rel() {
  peer_resolve_target
  printf 'build_%s_%s' "${IDF_TARGET}" "${IDF_VER_SLUG}"
}

function build_peer_ut() {
  peer_setup_idf
  peer_resolve_target
  command -v idf.py >/dev/null 2>&1 || peer_die "idf.py not found after IDF setup"

  local app_dir rel_build build_dir defaults
  app_dir="$(peer_test_app_dir)"
  [[ -d "${app_dir}" ]] || peer_die "test app not found: ${app_dir}"
  rel_build="$(peer_build_dir_rel)"
  build_dir="${app_dir}/${rel_build}"

  rm -f "${app_dir}/sdkconfig" "${app_dir}/sdkconfig.old" "${app_dir}/dependencies.lock"
  rm -rf "${app_dir}/managed_components" "${build_dir}"
  mkdir -p "${build_dir}"

  defaults="sdkconfig.defaults"
  if [[ -f "${app_dir}/sdkconfig.defaults.${IDF_TARGET}" ]]; then
    defaults="${defaults};sdkconfig.defaults.${IDF_TARGET}"
  fi
  if [[ -f "${app_dir}/sdkconfig.ci" ]]; then
    defaults="${defaults};sdkconfig.ci"
  fi

  peer_log "build ${app_dir} build_target=${BUILD_TARGET} idf_target=${IDF_TARGET} idf=${IDF_VER_NAME} preview=${IDF_PREVIEW} build_dir=${rel_build}"
  peer_time "idf.py build" peer_idf \
    -C "${app_dir}" \
    -B "${build_dir}" \
    -DIDF_TARGET="${IDF_TARGET}" \
    -DSDKCONFIG="${build_dir}/sdkconfig" \
    -DSDKCONFIG_DEFAULTS="${defaults}" \
    build
  peer_log "build OK: ${build_dir}"
}

# Placeholder overwritten by pytest_peer_ut.py when the suite finishes.
# If flashing or prepare crashes, the report job still has the job URL.
function peer_write_result_stub() {
  peer_resolve_target
  local log_dir
  log_dir="$(peer_component_dir)/ci_logs/${IDF_TARGET}_${IDF_VER_SLUG}"
  mkdir -p "${log_dir}"
  LOG_DIR="${log_dir}" \
    IDF_TARGET="${IDF_TARGET}" \
    IDF_VER_SLUG="${IDF_VER_SLUG}" \
    IDF_VER_NAME="${IDF_VER_NAME}" \
    python3 - <<'PY'
import json
import os
from pathlib import Path

path = Path(os.environ["LOG_DIR"]) / "ut-results.json"
if path.exists():
    raise SystemExit(0)
path.write_text(
    json.dumps(
        {
            "target": os.environ["IDF_TARGET"],
            "idf": os.environ.get("IDF_VER_NAME") or os.environ.get("IDF_VER_SLUG"),
            "idf_slug": os.environ.get("IDF_VER_SLUG"),
            "job_url": os.environ.get("CI_JOB_URL", ""),
            "ok": False,
            "error": "pytest did not finish",
            "cases": [],
        },
        indent=2,
    )
    + "\n",
    encoding="utf-8",
)
PY
}

function pytest_peer_ut() {
  # Binaries come from the build job. Do not look up idf.py or compile again.
  peer_resolve_target

  local app_dir rel_build junit_root
  app_dir="$(peer_test_app_dir)"
  rel_build="$(peer_build_dir_rel)"
  export ESPBAUD="${ESPBAUD:-115200}"
  [[ -d "${app_dir}/${rel_build}" ]] || peer_die "missing build artifacts: ${app_dir}/${rel_build}"

  peer_write_result_stub
  peer_log "pytest ${app_dir} build_target=${BUILD_TARGET} idf_target=${IDF_TARGET} idf=${IDF_VER_NAME} build_dir=${rel_build}"
  junit_root="${CI_PROJECT_DIR:-$(pwd)}"
  # -s so prepare.py timings show up while the test is still running.
  pytest -s -p no:idf-ci "${app_dir}" \
    --override-ini python_files=pytest_*.py \
    --target "${IDF_TARGET}" \
    -m "${IDF_TARGET}" \
    --junitxml="${junit_root}/XUNIT_RESULT_${IDF_TARGET}_${IDF_VER_SLUG}.xml" \
    --embedded-services esp,idf \
    --esptool-baud "${ESPBAUD}" \
    --build-dir "${rel_build}" \
    --parallel-count 1 \
    --parallel-index 1
}
