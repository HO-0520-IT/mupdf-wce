#!/bin/bash
# Link the Windows CE test executable against the static MuPDF library.
# Everything except the sysroot libs is local; nothing under /usr is modified.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${MUPDF_SRC:-$ROOT}
OUT=$ROOT/build/ce

arm-mingw32ce-gcc -std=gnu11 -O2 -DNDEBUG -DTOFU_CJK_EXT -DTOFU_SIL \
  -DDEFAULT_PDF_PATH='"/\\test.pdf"' -DDEFAULT_PPM_PATH='"/\\out.ppm"' \
  -I"$ROOT/compat" \
  -I"$SRC/include" \
  -I"$SRC/thirdparty/jbig2dec" \
  -I"$SRC/thirdparty/openjpeg/src/lib/openjp2" \
  -I"$SRC/thirdparty/lcms2/include" \
  -I/usr/arm-mingw32ce/include/freetype2 \
  "$ROOT/test/render_test.c" -o "$OUT/render_test.exe" \
  "$ROOT/lib/libmupdf.a" \
  -lfreetype -lpng -lz -ljpeg -lbz2 -lcoredll -lm

cp "$OUT/render_test.exe" "$OUT/render_test.unstripped.exe"
arm-mingw32ce-strip "$OUT/render_test.exe"
ls -l "$ROOT/lib/libmupdf.a" "$OUT/render_test.exe" "$OUT/render_test.unstripped.exe"
arm-mingw32ce-size "$OUT/render_test.exe" || true
