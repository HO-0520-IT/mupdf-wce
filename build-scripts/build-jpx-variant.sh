#!/bin/bash
# Build a diagnostic libmupdf.a copy whose load-jpx.o has JPX timing and,
# optionally, a forced reduced resolution. The product lib is not modified.
#   $1 = output .a   $2 = force reduce levels (empty or 1/2)
#   $3 = timing (default 1; 0 = product, no FZ_JPX_TIMING)
#   $4 = no-draw diagnostic (default 0; 1 = FZ_JPX_NO_DRAW)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${MUPDF_SRC:-$ROOT/src/mupdf-1.28.6-source}
OUT=$1
FORCE=${2:-}
TIMING=${3:-1}
NODRAW=${4:-0}
CC=${CC:-arm-mingw32ce-gcc}
AR=${AR:-arm-mingw32ce-ar}

DEFS="
 -DFZ_ENABLE_PDF=1
 -DFZ_ENABLE_XPS=0
 -DFZ_ENABLE_SVG=0
 -DFZ_ENABLE_CBZ=0
 -DFZ_ENABLE_IMG=0
 -DFZ_ENABLE_HTML=0
 -DFZ_ENABLE_HTML_ENGINE=0
 -DFZ_ENABLE_EPUB=0
 -DFZ_ENABLE_FB2=0
 -DFZ_ENABLE_MOBI=0
 -DFZ_ENABLE_OFFICE=0
 -DFZ_ENABLE_TXT=0
 -DFZ_ENABLE_MD=0
 -DFZ_ENABLE_JS=0
 -DFZ_ENABLE_BROTLI=0
 -DFZ_ENABLE_HYPHEN=0
 -DFZ_ENABLE_BARCODE=0
 -DFZ_ENABLE_DOCX_OUTPUT=0
 -DFZ_ENABLE_ODT_OUTPUT=0
 -DFZ_ENABLE_OCR_OUTPUT=0
 -DFZ_ENABLE_JPX=1
 -DTOFU_CJK_EXT
 -DTOFU_SIL
 -DHAVE_STDINT_H
 -DHAVE_LCMS2MT
 -DLCMS2MT_PREFIX=lcms2mt_
 -DSHARE_JPEG
 -DHAVE_OBJCOPY
 -DNDEBUG
"
INC="-I$ROOT/compat
 -I$ROOT/build-scripts/openjpeg
 -I$SRC/include
 -I$SRC/source
 -I$SRC/thirdparty/jbig2dec
 -I$SRC/thirdparty/openjpeg/src/lib/openjp2
 -I$SRC/thirdparty/lcms2/include
 -I/usr/arm-mingw32ce/include/freetype2"
CFLAGS="-std=gnu11 -O2 -fno-strict-aliasing -fsigned-char -Wno-implicit-function-declaration -Wno-pointer-sign $DEFS $INC"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
EXTRA=""
if [ "$TIMING" = "1" ]; then
    EXTRA="-DFZ_JPX_TIMING=1"
fi
if [ -n "$FORCE" ]; then
    EXTRA="$EXTRA -DFZ_JPX_TEST_FORCE_REDUCE=$FORCE"
fi
if [ "$NODRAW" = "1" ]; then
    EXTRA="$EXTRA -DFZ_JPX_NO_DRAW=1"
fi
$CC $CFLAGS $EXTRA -c "$SRC/source/fitz/load-jpx.c" -o "$TMP/load-jpx.o"
$CC $CFLAGS -c "$SRC/source/fitz/image.c" -o "$TMP/core-image.o"
cp "$ROOT/lib/libmupdf.a" "$OUT"
OUT_ABS=$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")

# load-jpx.o is unique.
while $AR t "$OUT" | grep -qx 'load-jpx.o'; do
  $AR d "$OUT" load-jpx.o
done
$AR r "$OUT" "$TMP/load-jpx.o"

# The archive historically had two image.o members: the first is
# source/fitz/image.c (replace it), the second is openjpeg's image.c, which
# defines the fz_opj_* wrappers and must be preserved. Save openjpeg's object
# under a unique member name, remove all image.o, then append the fresh core
# object plus the preserved openjpeg object.
if $AR t "$OUT" | grep -qx 'openjpeg-image.o'; then
  ( cd "$TMP" && $AR p "$OUT_ABS" openjpeg-image.o > openjpeg-image.o )
elif [ "$($AR t "$OUT" | grep -cx 'image.o' || true)" -ge 2 ]; then
  ( cd "$TMP" && $AR xN 2 "$OUT_ABS" image.o && mv image.o openjpeg-image.o )
else
  echo "ERROR: openjpeg image.o not found in $OUT" >&2
  exit 1
fi
for m in image.o core-image.o openjpeg-image.o; do
  while $AR t "$OUT" | grep -qx "$m"; do
    $AR d "$OUT" "$m"
  done
done
$AR q "$OUT" "$TMP/core-image.o" "$TMP/openjpeg-image.o"
$AR s "$OUT"
ci=$($AR t "$OUT" | grep -cx 'core-image.o' || true)
oi=$($AR t "$OUT" | grep -cx 'openjpeg-image.o' || true)
echo "  archive: core-image.o=$ci openjpeg-image.o=$oi"
lj=$($AR t "$OUT" | grep -c '^load-jpx\.o$' || true)
ci=$($AR t "$OUT" | grep -c '^core-image\.o$' || true)
oi=$($AR t "$OUT" | grep -c '^openjpeg-image\.o$' || true)
echo "$OUT: load-jpx.o=$lj core-image.o=$ci openjpeg-image.o=$oi force=${FORCE:-auto/full} timing=$TIMING size=$(stat -c%s "$OUT")"
test "$lj" = "1" && test "$ci" = "1" && test "$oi" = "1"
