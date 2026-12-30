#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MARIS_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
UE_BUILD_SH="${UE59_BUILD_SH:-${UE59_ROOT:-$HOME/UE/5.9.0-preview2}/Engine/Build/BatchFiles/Linux/Build.sh}"

if [ "${BUILD_ACOUSTIC_CORE:-0}" = "1" ]; then
  echo "[build_all] 0/2 Building CUDA/OptiX acoustic_core from ocean-acoustic-fls..."
  CORE_ROOT=""
  if [ -f "${MARIS_ROOT}/third_party/ocean-acoustic-fls/core/CMakeLists.txt" ]; then
    CORE_ROOT="${MARIS_ROOT}/third_party/ocean-acoustic-fls"
  elif [ -f "${MARIS_ROOT}/../ocean-acoustic-fls/core/CMakeLists.txt" ]; then
    CORE_ROOT="$(cd "${MARIS_ROOT}/../ocean-acoustic-fls" && pwd)"
  else
    echo "[build_all] ERROR: ocean-acoustic-fls core source not found; run git submodule update --init." >&2
    exit 1
  fi

  OPTIX_DIR="${OPTIX_ROOT:-}"
  if [ -z "${OPTIX_DIR}" ]; then
    if [ -f "${CORE_ROOT}/third_party/optix/include/optix.h" ]; then
      OPTIX_DIR="${CORE_ROOT}/third_party/optix"
    elif [ -f "${MARIS_ROOT}/../ocean-acoustic-fls/third_party/optix/include/optix.h" ]; then
      OPTIX_DIR="$(cd "${MARIS_ROOT}/../ocean-acoustic-fls/third_party/optix" && pwd)"
    fi
  fi

  CUDA_ARGS=()
  if ! command -v nvcc >/dev/null 2>&1; then
    for cuda_dir in "${CUDA_HOME:-}" "${CUDAToolkit_ROOT:-}" "$HOME/cuda-12.4" "/usr/local/cuda"; do
      if [ -n "${cuda_dir}" ] && [ -x "${cuda_dir}/bin/nvcc" ]; then
        CUDA_ARGS+=(-DCMAKE_CUDA_COMPILER="${cuda_dir}/bin/nvcc" -DCUDAToolkit_ROOT="${cuda_dir}")
        break
      fi
    done
  fi

  CORE_BUILD_DIR="${MARIS_ROOT}/acoustic_core/build"
  mkdir -p "${CORE_BUILD_DIR}"
  cmake -S "${CORE_ROOT}/core" -B "${CORE_BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DACOUSTIC_CUDA_ARCH="${ACOUSTIC_CUDA_ARCH:-86}" \
    ${CUDA_ARGS[@]+"${CUDA_ARGS[@]}"} \
    ${OPTIX_DIR:+-DOPTIX_ROOT="${OPTIX_DIR}"}
  cmake --build "${CORE_BUILD_DIR}" -j"$(nproc)"
fi

echo "[build_all] 1/2 Building Rust maris_runtime..."
if [ -f "$HOME/.cargo/env" ]; then
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
fi
cargo build --release --manifest-path "${MARIS_ROOT}/runtime/Cargo.toml"

if [ -x "${UE_BUILD_SH}" ]; then
  UE_EXTRA_ARGS=()
  if [ "${UE_NO_HOT_RELOAD:-auto}" = "1" ]; then
    UE_EXTRA_ARGS+=(-NoHotReload)
  elif [ "${UE_NO_HOT_RELOAD:-auto}" = "auto" ] && pgrep -f "UnrealEditor.*MarisSim.uproject" >/dev/null 2>&1; then
    echo "[build_all] Detected running MarisSim UnrealEditor; passing -NoHotReload."
    UE_EXTRA_ARGS+=(-NoHotReload)
  fi
  echo "[build_all] 2/2 Building MarisSimEditor (UE 5.9)..."
  "${UE_BUILD_SH}" MarisSimEditor Linux Development \
    -Project="${MARIS_ROOT}/unreal/MarisSim.uproject" -WaitMutex "${UE_EXTRA_ARGS[@]}"
else
  echo "[build_all] UE 5.9 Build.sh not found at ${UE_BUILD_SH}; set UE59_ROOT or UE59_BUILD_SH to compile MarisSimEditor."
fi
