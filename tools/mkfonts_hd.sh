#!/bin/sh
# Regenerates ui/fonts/hd/*.c: the CYD fonts at 2x and 3x for the desktop/Android builds (MESHSYD_DPI),
# with the same glyph ranges as ui/fonts/*.c. Needs Python with Pillow + fontTools (tools/mkfont.py).
#
#   tools/mkfonts_hd.sh <inter-ttf-dir> <fa-webfonts-dir>
#     <inter-ttf-dir>     Inter 4.1, extras/ttf from github.com/rsms/inter/releases (Inter-4.1.zip)
#     <fa-webfonts-dir>   Font Awesome 5.15.4 Free, webfonts/ from fontawesome-free-5.15.4-web.zip
#   PYTHON=/path/to/python to pick the interpreter (default python3).
#
# Inter 4.1 reproduces ui/fonts/inter_12.c byte for byte. The CYD icon font (fa5.ttf) was Solid + Brands
# merged; here the Bluetooth glyph (U+F294, Brands) is its own small font, chained as a fallback
# (ui/fonts/hd/meshsyd_density.cpp).
set -e
INTER=$1; FA=$2
[ -f "$INTER/Inter-Regular.ttf" ] && [ -f "$FA/fa-solid-900.ttf" ] || { sed -n '2,10p' "$0"; exit 2; }
PY=${PYTHON:-python3}
cd "$(dirname "$0")/.."
ranges() {   # the glyph ranges of an existing CYD font
  $PY -c "import re,sys; s=open(sys.argv[1]).read(); print(','.join('0x%X-0x%X' % (int(a), int(a)+int(n)-1) for a, n in re.findall(r'range_start = (\d+), \.range_length = (\d+)', s)))" "$1"
}
gen() {      # gen <cyd font name> <source ttf> <cyd px>
  r=$(ranges "ui/fonts/$1.c")
  for k in 2 3; do $PY tools/mkfont.py "$2" $(($3 * k)) "$1_x$k" "$r" "ui/fonts/hd/$1_x$k.c"; done
}
mkdir -p ui/fonts/hd
gen inter_10  "$INTER/Inter-Medium.ttf"   10
gen inter_12  "$INTER/Inter-Regular.ttf"  12
gen inter_12b "$INTER/Inter-SemiBold.ttf" 12
gen inter_14  "$INTER/Inter-Medium.ttf"   14
gen inter_16b "$INTER/Inter-SemiBold.ttf" 16
gen inter_17b "$INTER/Inter-SemiBold.ttf" 17
gen inter_46b "$INTER/Inter-Bold.ttf"     46
gen icons_14  "$FA/fa-solid-900.ttf"      14
gen icons_18  "$FA/fa-solid-900.ttf"      18
for px in 14 18; do for k in 2 3; do
  $PY tools/mkfont.py "$FA/fa-brands-400.ttf" $((px * k)) "icons_brands_${px}_x$k" "0xF294" "ui/fonts/hd/icons_brands_${px}_x$k.c"
done; done
