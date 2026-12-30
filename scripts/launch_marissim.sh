#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MARIS_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
UE_EDITOR="${UE59_EDITOR_BIN:-${UE59_ROOT:-$HOME/UE/5.9.0-preview2}/Engine/Binaries/Linux/UnrealEditor}"

# Plan A multi-worktree guardrail: prevent launching a second UnrealEditor or launching UE from a linked worktree.
if [ -f "${MARIS_ROOT}/.git" ] && [ "${ALLOW_WORKTREE_UE:-0}" != "1" ]; then
  echo "[launch_marissim] Blocked: refusing to launch UnrealEditor from a linked worktree (${MARIS_ROOT})." >&2
  echo "[launch_marissim] Run UnrealEditor from the main checkout, or set ALLOW_WORKTREE_UE=1 to override." >&2
  exit 1
fi

if [ "${ALLOW_MULTI_UE:-0}" != "1" ] && pgrep -f "UnrealEditor.*MarisSim\.uproject" >/dev/null 2>&1; then
  echo "[launch_marissim] Blocked: another MarisSim UnrealEditor instance is already running." >&2
  echo "[launch_marissim] Close the existing instance first (avoids OOM and port 6766/Zen conflicts), or set ALLOW_MULTI_UE=1 to override." >&2
  exit 1
fi

if [ ! -x "${UE_EDITOR}" ]; then
  echo "[launch_marissim] UnrealEditor not found at ${UE_EDITOR}; set UE59_ROOT or UE59_EDITOR_BIN." >&2
  exit 1
fi

export DISPLAY="${DISPLAY:-:1}"
if [ -f "${MARIS_ROOT}/acoustic_core/build/libacoustic_core.so" ]; then
  export ACOUSTIC_CORE_LIB="${ACOUSTIC_CORE_LIB:-${MARIS_ROOT}/acoustic_core/build/libacoustic_core.so}"
fi
if [ -f "${MARIS_ROOT}/runtime/target/release/libmaris_runtime.so" ]; then
  export MARIS_RUNTIME_LIB="${MARIS_RUNTIME_LIB:-${MARIS_ROOT}/runtime/target/release/libmaris_runtime.so}"
fi

exec "${UE_EDITOR}" "${MARIS_ROOT}/unreal/MarisSim.uproject" \
  /MarisSimFrontend/Maps/L_MainMenu \
  -game \
  -nosplash \
  -nosound \
  -WINDOWED \
  -ResX="${MARIS_RES_X:-1280}" \
  -ResY="${MARIS_RES_Y:-720}" \
  "$@"
