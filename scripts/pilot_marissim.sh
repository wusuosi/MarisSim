#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MARIS_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
if [ -z "${PY_BIN:-}" ]; then
  GIT_COMMON_DIR="$(git -C "${MARIS_ROOT}" rev-parse --git-common-dir 2>/dev/null || true)"
  MAIN_ROOT=""
  if [ -n "${GIT_COMMON_DIR}" ]; then
    MAIN_ROOT="$(cd "${MARIS_ROOT}" && cd "${GIT_COMMON_DIR}/.." && pwd)"
  fi
  if [ -x "${MARIS_ROOT}/.venv/bin/python" ]; then
    PY_BIN="${MARIS_ROOT}/.venv/bin/python"
  elif [ -n "${MAIN_ROOT}" ] && [ -x "${MAIN_ROOT}/.venv/bin/python" ]; then
    PY_BIN="${MAIN_ROOT}/.venv/bin/python"
  elif [ -x "${MARIS_ROOT}/../ocean-acoustic-fls/.venv/bin/python" ]; then
    PY_BIN="${MARIS_ROOT}/../ocean-acoustic-fls/.venv/bin/python"
  elif [ -n "${MAIN_ROOT}" ] && [ -x "${MAIN_ROOT}/../ocean-acoustic-fls/.venv/bin/python" ]; then
    PY_BIN="${MAIN_ROOT}/../ocean-acoustic-fls/.venv/bin/python"
  else
    PY_BIN="python3"
  fi
fi

export DISPLAY="${DISPLAY:-:1}"
exec "${PY_BIN}" "${MARIS_ROOT}/python/viewer/marissim_pilot.py" "$@"
