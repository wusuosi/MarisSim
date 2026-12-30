#!/usr/bin/env bash
# Optional Linux helper for offline calibration from the existing Play 2 mesh.
# Build a local decoder only. Upstream code and binary are never committed.
set -euo pipefail
root="$(cd "$(dirname "$0")"/.. && pwd)"
target="$root/environments/sim2real/tools"
mkdir -p "$target"
work="$(mktemp -d "$target/ooz-XXXXXX")"
trap 'rm -rf "$work"' EXIT
cd "$work"
for src in kraken.cpp bitknit.cpp lzna.cpp; do
    curl -fsSL --max-time 60 "https://raw.githubusercontent.com/powzix/ooz/master/$src" -o "$src"
done
sha256sum -c - <<'HASH'
20c48a30db54efa7681f8c9c674f2a16f081373872d033885a6fdf244b9cff01  kraken.cpp
6e448d52fe485032e8b7aaf3efff2f0efd6394c776d0c6b14f91d2e1d286ed73  bitknit.cpp
8fc3fa71d814918f4a286d076c38a155ae8d93375281d796e2feba8ab866c712  lzna.cpp
HASH
# Remove Windows CLI. Provide only the MSVC intrinsics used by the decoder.
sed -i '/^\/\/ The decompressor will write/,$d' kraken.cpp
sed -i 's/__int64/long long/g' ./*.cpp
cat >stdafx.h <<'HEADER'
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <immintrin.h>
#include <stdint.h>
#include <algorithm>
using std::min;
using std::max;
using byte = unsigned char;
using uint8 = unsigned char;
using uint32 = unsigned int;
using uint64 = unsigned long long;
using int64 = long long;
using int32 = int;
using uint16 = unsigned short;
using int16 = short;
using uint = unsigned int;
#define __forceinline inline
#define _byteswap_ulong __builtin_bswap32
#define _byteswap_uint64 __builtin_bswap64
#define _byteswap_ushort __builtin_bswap16
#define _BitScanReverse(a,b) (*(a)=31-__builtin_clz(b))
#define _BitScanForward(a,b) (*(a)=__builtin_ctz(b))
#undef _rotl
#define _rotl(x,n) (((x)<<(n))|((x)>>(32-(n))))
HEADER
g++ -std=c++17 -O2 -msse4.2 -fPIC -shared ./*.cpp -o libooz.so
mv libooz.so "$target/"
