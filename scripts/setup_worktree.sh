#!/usr/bin/env bash
set -euo pipefail

# Lightweight worktree bootstrapper for MarisSim (Plan A: 1 UE main repo + N lightweight code worktrees).
# Links shared local binaries/venv from the main checkout without duplicating heavy UE assets or
# polluting Git history, and prints worktree-isolated runtime environment variables.
#
# Usage:
#   ./scripts/setup_worktree.sh                  # Default lightweight mode (acoustic_core/build + .venv)
#   ./scripts/setup_worktree.sh --link-env-assets # Also symlink MarisEnv_*/Content from main repo (read-only caution)
#   eval "$(./scripts/setup_worktree.sh --env)"  # Export isolated MARIS_SESSION_ID and library paths

LINK_ENV_ASSETS=0
ENV_ONLY=0

for arg in "$@"; do
  case "${arg}" in
    --link-env-assets)
      LINK_ENV_ASSETS=1
      ;;
    --env)
      ENV_ONLY=1
      ;;
    -h|--help)
      sed -n '4,12p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "[setup_worktree] Unknown option: ${arg}" >&2
      exit 2
      ;;
  esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORKTREE_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
GIT_COMMON_DIR="$(git -C "${WORKTREE_ROOT}" rev-parse --git-common-dir 2>/dev/null || true)"

if [ -z "${GIT_COMMON_DIR}" ]; then
  echo "[setup_worktree] Error: ${WORKTREE_ROOT} is not inside a Git repository." >&2
  exit 1
fi

MAIN_ROOT="$(cd "${WORKTREE_ROOT}" && cd "${GIT_COMMON_DIR}/.." && pwd)"
IS_MAIN=0
if [ "${WORKTREE_ROOT}" = "${MAIN_ROOT}" ]; then
  IS_MAIN=1
fi

# Ensure repository-managed Git hooks are active across main checkout and all worktrees.
if [ -d "${WORKTREE_ROOT}/.githooks" ]; then
  cur_hooks="$(git -C "${WORKTREE_ROOT}" config --get core.hooksPath 2>/dev/null || true)"
  if [ "${cur_hooks}" != ".githooks" ]; then
    git -C "${WORKTREE_ROOT}" config core.hooksPath .githooks
    [ "${ENV_ONLY}" -eq 0 ] && echo "[setup_worktree] Enabled git core.hooksPath = .githooks"
  fi
fi

# Generate a deterministic, safe session_id per worktree to prevent UDS/SHM collisions.
WT_BASENAME="$(basename "${WORKTREE_ROOT}")"
WT_HASH="$(printf '%s' "${WORKTREE_ROOT}" | sha256sum | cut -c1-8)"
WT_SLUG="$(printf '%s' "${WT_BASENAME}" | tr -c 'A-Za-z0-9_' '_' | sed 's/^_//;s/_$//')"
SESSION_ID="wt_${WT_SLUG:-maris}_${WT_HASH}"

link_if_missing() {
  local src="$1"
  local dst="$2"
  local label="$3"

  if [ ! -e "${src}" ]; then
    [ "${ENV_ONLY}" -eq 0 ] && echo "[setup_worktree] Skip ${label}: source not found (${src})"
    return 0
  fi

  if [ -L "${dst}" ]; then
    local cur
    cur="$(readlink -f "${dst}" || true)"
    if [ "${cur}" = "$(readlink -f "${src}")" ]; then
      [ "${ENV_ONLY}" -eq 0 ] && echo "[setup_worktree] OK ${label}: already linked -> ${src}"
      return 0
    fi
    [ "${ENV_ONLY}" -eq 0 ] && echo "[setup_worktree] Skip ${label}: symlink exists pointing elsewhere (${cur})"
    return 0
  fi

  if [ -e "${dst}" ]; then
    [ "${ENV_ONLY}" -eq 0 ] && echo "[setup_worktree] Skip ${label}: local path already exists (${dst})"
    return 0
  fi

  mkdir -p "$(dirname "${dst}")"
  ln -s "${src}" "${dst}"
  [ "${ENV_ONLY}" -eq 0 ] && echo "[setup_worktree] Linked ${label}: ${dst} -> ${src}"
}

if [ "${IS_MAIN}" -eq 0 ]; then
  # 1. Link compiled OptiX/CUDA acoustic core library (.so + .ptx)
  link_if_missing "${MAIN_ROOT}/acoustic_core/build" "${WORKTREE_ROOT}/acoustic_core/build" "acoustic_core/build"

  # 2. Link shared Python virtualenv if available
  if [ -d "${MAIN_ROOT}/.venv" ]; then
    link_if_missing "${MAIN_ROOT}/.venv" "${WORKTREE_ROOT}/.venv" ".venv"
  elif [ -d "${MAIN_ROOT}/../ocean-acoustic-fls/.venv" ]; then
    link_if_missing "${MAIN_ROOT}/../ocean-acoustic-fls/.venv" "${WORKTREE_ROOT}/.venv" ".venv (ocean-acoustic-fls)"
  fi

  # 3. Optional: link heavy UE environment asset subdirs (Meshes + heavy Textures, excluding tracked Caustics/Materials/Maps)
  if [ "${LINK_ENV_ASSETS}" -eq 1 ]; then
    for plugin_dir in "${MAIN_ROOT}"/unreal/Plugins/MarisEnv_*; do
      [ -d "${plugin_dir}/Content" ] || continue
      plugin_name="$(basename "${plugin_dir}")"
      if [ -d "${plugin_dir}/Content/Meshes" ]; then
        link_if_missing \
          "${plugin_dir}/Content/Meshes" \
          "${WORKTREE_ROOT}/unreal/Plugins/${plugin_name}/Content/Meshes" \
          "unreal/Plugins/${plugin_name}/Content/Meshes"
      fi
      if [ -d "${plugin_dir}/Content/Textures" ]; then
        for tex_dir in "${plugin_dir}"/Content/Textures/*; do
          [ -d "${tex_dir}" ] || continue
          tex_name="$(basename "${tex_dir}")"
          [ "${tex_name}" = "Caustics" ] && continue
          link_if_missing \
            "${tex_dir}" \
            "${WORKTREE_ROOT}/unreal/Plugins/${plugin_name}/Content/Textures/${tex_name}" \
            "unreal/Plugins/${plugin_name}/Content/Textures/${tex_name}"
        done
      fi
    done
    if [ "${ENV_ONLY}" -eq 0 ]; then
      echo "[setup_worktree] WARNING: MarisEnv_*/Content/{Meshes,Textures} are symlinked to main repo. Do NOT open a second UnrealEditor to edit .umap/.uasset concurrently."
    fi
  fi
else
  if [ "${ENV_ONLY}" -eq 0 ]; then
    echo "[setup_worktree] Running in main checkout (${MAIN_ROOT}); no symlinks needed."
  fi
fi

# Resolve runtime exports
ACOUSTIC_LIB=""
if [ -f "${WORKTREE_ROOT}/acoustic_core/build/libacoustic_core.so" ]; then
  ACOUSTIC_LIB="${WORKTREE_ROOT}/acoustic_core/build/libacoustic_core.so"
elif [ -f "${MAIN_ROOT}/acoustic_core/build/libacoustic_core.so" ]; then
  ACOUSTIC_LIB="${MAIN_ROOT}/acoustic_core/build/libacoustic_core.so"
fi

RUNTIME_LIB=""
if [ -f "${WORKTREE_ROOT}/runtime/target/release/libmaris_runtime.so" ]; then
  RUNTIME_LIB="${WORKTREE_ROOT}/runtime/target/release/libmaris_runtime.so"
elif [ -f "${MAIN_ROOT}/runtime/target/release/libmaris_runtime.so" ]; then
  RUNTIME_LIB="${MAIN_ROOT}/runtime/target/release/libmaris_runtime.so"
fi

PY_BIN_RESOLVED=""
if [ -x "${WORKTREE_ROOT}/.venv/bin/python" ]; then
  PY_BIN_RESOLVED="${WORKTREE_ROOT}/.venv/bin/python"
elif [ -x "${MAIN_ROOT}/.venv/bin/python" ]; then
  PY_BIN_RESOLVED="${MAIN_ROOT}/.venv/bin/python"
elif [ -x "${MAIN_ROOT}/../ocean-acoustic-fls/.venv/bin/python" ]; then
  PY_BIN_RESOLVED="${MAIN_ROOT}/../ocean-acoustic-fls/.venv/bin/python"
fi

if [ "${ENV_ONLY}" -eq 1 ]; then
  printf 'export MARIS_SESSION_ID=%q\n' "${SESSION_ID}"
  [ -n "${ACOUSTIC_LIB}" ] && printf 'export ACOUSTIC_CORE_LIB=%q\n' "${ACOUSTIC_LIB}"
  [ -n "${RUNTIME_LIB}" ] && printf 'export MARIS_RUNTIME_LIB=%q\n' "${RUNTIME_LIB}"
  [ -n "${PY_BIN_RESOLVED}" ] && printf 'export PY_BIN=%q\n' "${PY_BIN_RESOLVED}"
  exit 0
fi

echo ""
echo "[setup_worktree] Worktree ready: ${WORKTREE_ROOT}"
echo "[setup_worktree] Main checkout : ${MAIN_ROOT}"
echo "[setup_worktree] Suggested env (run: eval \"\$(./scripts/setup_worktree.sh --env)\"):"
echo "  export MARIS_SESSION_ID=${SESSION_ID}"
[ -n "${ACOUSTIC_LIB}" ] && echo "  export ACOUSTIC_CORE_LIB=${ACOUSTIC_LIB}"
[ -n "${RUNTIME_LIB}" ] && echo "  export MARIS_RUNTIME_LIB=${RUNTIME_LIB}"
[ -n "${PY_BIN_RESOLVED}" ] && echo "  export PY_BIN=${PY_BIN_RESOLVED}"
