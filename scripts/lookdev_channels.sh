#!/usr/bin/env bash
# Build linear PBR channels from a clean strip of the measured lab frame.
# Input is the original 1024x768 fourth photograph. Do not bake scene lighting.
set -euo pipefail
photo="${1:?Pass the original fourth photograph}"
out="${2:?Pass a new output directory}"
test "$(identify -format '%wx%h' "$photo")" = 1024x768
mkdir "$out"
# Rectify an unmarked strip on the long side of the front top rail.
convert "$photo" -alpha off -virtual-pixel mirror -define distort:viewport=384x64+0+0 \
  -distort Perspective '550,618 0,0 979,425 383,0 979,489 383,63 557,687 0,63' +repage "$out/strip.png"
# Keep zinc microstructure only. Remove the low-frequency illumination gradient.
convert "$out/strip.png" -colorspace Gray \( +clone -blur 0x3.2 \) \
  -define compose:args='0,-1,1,0.5' -compose Mathematics -composite -compose Over \
  -filter Lanczos -resize 1024x192! \( +clone -flop \) +append \( +clone -flip \) -append \
  -write mpr:spangle +delete -size 2048x2048 tile:mpr:spangle -depth 16 "$out/strip_tile.png"
# Decorrelate the short side with two phase-shifted copies of the same measurement.
convert "$out/strip_tile.png" \
  \( +clone -rotate 90 -roll +353+732 \) \
  \( -clone 0 -roll +474-106 \) -evaluate-sequence mean -level 15%,85% -depth 16 "$out/micro.png"
convert "$out/micro.png" -level 10%,90% +level 48%,98% -set colorspace sRGB -depth 8 "PNG24:$out/T_Galvanized_BC.png"
convert "$out/micro.png" -blur 0x1.5 -level 15%,85% +level 12%,49% -set colorspace sRGB -depth 8 "PNG24:$out/T_Galvanized_R.png"
# Tangent-space slope from the fine texture. The edge roll is confined to UV0
# boundaries on the existing cubes and never changes source mesh normals.
convert "$out/micro.png" -resize 1024x1024! -virtual-pixel tile -blur 0x0.7 \
  \( +clone -bias 50% -convolve '0,0,0,0.17,0,-0.17,0,0,0' -fx 'u-0.42*exp(-i/9)+0.42*exp(-(w-i-1)/9)' \) \
  \( -clone 0 -bias 50% -convolve '0,-0.20,0,0,0,0,0,0.20,0' -fx 'u-0.42*exp(-j/9)+0.42*exp(-(h-j-1)/9)' \) \
  \( -clone 0 -evaluate set 100% \) -delete 0 -set colorspace sRGB -combine -depth 8 "PNG24:$out/T_Galvanized_N.png"
(cd "$out" && sha256sum *.png > textures.sha256)
