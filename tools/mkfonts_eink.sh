#!/bin/sh
# Regenerates ui/fonts/eink/*.c: 1-bit fonts for e-paper builds (MESHSYD_EPD), under the same symbol names as
# ui/fonts/*.c (inter_12, icons_14, ...) and with the same glyph ranges, so the UI code is unchanged: an e-ink
# env lists ui/fonts/eink/*.c instead of ui/fonts/*.c. Rendered by FreeType in monochrome mode with hinting
# (tools/ttf2lv1.c), not anti-aliased and thresholded (ragged at 10-12 px). DejaVu Sans is wider than Inter,
# so 17b uses 16 px and the 46 px clock 40 px (approved in the e-ink mocks, notes section 10).
#
#   tools/mkfonts_eink.sh <DejaVuSans.ttf> <fa5.ttf>
#     DejaVuSans.ttf   e.g. .pio/libdeps/<env>/lvgl/scripts/built_in_font/DejaVuSans.ttf (bold is synthetic)
#     fa5.ttf          Font Awesome 5 Free Solid + Brands merged (the CYD icon font's source)
# Needs FreeType (brew install freetype); ttf2lv1 is built into $TMPDIR.
set -e
DV=$1; FA=$2
[ -f "$DV" ] && [ -f "$FA" ] || { sed -n '2,12p' "$0"; exit 2; }
cd "$(dirname "$0")/.."
T=${TMPDIR:-/tmp}/ttf2lv1
cc -O2 -o "$T" tools/ttf2lv1.c $(pkg-config --cflags --libs freetype2)
ranges() {   # the glyph ranges of an existing font
  python3 -c "import re,sys; s=open(sys.argv[1]).read(); print(','.join('0x%X-0x%X' % (int(a), int(a)+int(n)-1) for a, n in re.findall(r'range_start = (\d+), \.range_length = (\d+)', s)))" "$1"
}
gen() {      # gen <name> <ttf> <px> [bold | w=<n>]   (w: stroke growth in 1/64 px)
  "$T" "$2" "$3" "$1" "$(ranges "ui/fonts/$1.c")" $4 > "ui/fonts/eink/$1.c"
  echo "$1: $3 px $4"
}
# Weights: plain DejaVu (1 px stems) for regular text; bold = the size-proportional synthetic bold. Tried heavier
# (w=48 regular): bolder but wide; a half-pixel weight (w=32) renders unevenly in 1 bit (stems 1 or 2 px).
REG=
bold() { echo bold; }
mkdir -p ui/fonts/eink
gen inter_10  "$DV" 10 $REG
gen inter_12  "$DV" 12 $REG
gen inter_12b "$DV" 12 $(bold 12)
gen inter_14  "$DV" 14 $REG
gen inter_16b "$DV" 16 $(bold 16)
gen inter_17b "$DV" 16 $(bold 16)
gen inter_46b "$DV" 40 $(bold 40)
gen icons_14  "$FA" 14
gen icons_18  "$FA" 18
