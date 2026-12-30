#!/usr/bin/env bash
# Reproduce the locked Phase 4 candidate in a fresh, local directory.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
python=/home/ps/Desktop/HoloOcean-develop/MarisSim/.venv/bin/python
core="$("$python" "$root/python/marissim/sonar/paths.py")"
name=${1:-v15-replay-$(date -u +%Y%m%dT%H%M%SZ)}
[[ $name =~ ^v15-[A-Za-z0-9_-]+$ && ! -L outputs && ! -L outputs/runs ]]
run="$root/outputs/runs/$name"
mkdir -p "$root/outputs/runs"
mkdir "$run"
export PYTHONPATH="$core/bindings/python:$root/python:$root" PYTHONDONTWRITEBYTECODE=1
export ACOUSTIC_CORE_LIB="$core/build/libacoustic_core.so"
export ACOUSTIC_PTX_PATH="$core/build/optix_acoustic_trace.ptx"
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=2 CUDA_CACHE_DISABLE=1 OPTIX_CACHE_PATH="$core/build/optix-cache"
export TMPDIR="$core/build"
PYTHONPATH="$root/python:${PYTHONPATH:-}" "$python" -m sim2real.tu160_sim2real.replay.calibrate > "$run/fit-final.json"
for action in lock fit layers test transfer; do
    PYTHONPATH="$root/python:${PYTHONPATH:-}" "$python" -u -m sim2real.tu160_sim2real.replay.offline "$action" "$run"
done
"$python" scripts/check_offline.py "$run" --archive-agc > "$run/audit.json"
for split in fit test transfer; do
    "$python" scripts/check_noise.py "$run" "$split"
done
echo "$run/audit.json"
