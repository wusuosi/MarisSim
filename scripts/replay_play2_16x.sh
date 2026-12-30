#!/usr/bin/env bash
# Original invocation stays fit/legacy. Explicit full-domain example:
# ./scripts/replay_play2_16x.sh transfer-extended --split transfer --domain extended
# Add --coverage-only for the CPU-only coverage report.
set -euo pipefail
cd "$(dirname "$0")/.."
python="$PWD/.venv/bin/python"
core=$("$python" python/marissim/sonar/paths.py)
export PYTHONPATH="$core/bindings/python:$PWD/python:$PWD" PYTHONDONTWRITEBYTECODE=1
export ACOUSTIC_CORE_LIB="$core/build/libacoustic_core.so"
export ACOUSTIC_PTX_PATH="$core/build/optix_acoustic_trace.ptx"
PYTHONPATH="$root/python:${PYTHONPATH:-}" exec "$python" -m sim2real.tu160_sim2real.replay.subdelay "$@"
