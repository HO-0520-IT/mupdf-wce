#!/bin/bash
# Build MuPDF 1.28.6 static library for Windows CE (arm-mingw32ce, GCC 9.3.0).
# PDF-viewer-only configuration. Run from anywhere; outputs into build/ce.
set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${MUPDF_SRC:-$ROOT}
OUT=${OUT:-$ROOT/build/ce}
CC=${CC:-arm-mingw32ce-gcc}
AR=${AR:-arm-mingw32ce-ar}
JOBS=${JOBS:-16}

mkdir -p "$OUT/obj" "$OUT/log"

# --- openjpeg configuration (generated, checked in) ---
# openjpeg's opj_config_private.h is a CMake generated file upstream (from
# opj_config_private.h.cmake.in). build-scripts/openjpeg/ contains the
# template plus the generated header for cegcc; keep them in sync.
"$ROOT/build-scripts/openjpeg/gen-opj-config.sh" --check

# --- local fixes live in the vendored source tree (git branch ce/1.28.6).
# build-scripts/patches/ is kept only as an export for upstream; never applied here.

# --- timing library with the ARM CMYK LUT kernel ----------------------
# libmupdf_asm_timing.a is the timing library above with pixmap.o rebuilt
# for FZ_CONVERT_ASM and the kernel object added; every other member is the
# same object, so the instrumentation and the rest of the code are identical
# and only the LUT row loop differs.  `ar r` replaces the existing pixmap.o
# member in place, keeping the archive order deterministic.
build_asm_timing_lib() {
  local dir="$OUT/obj/asm-timing"
  mkdir -p "$dir"
  $CC $CFLAGS -DFZ_CONVERT_ASM=1 -c "$SRC/source/fitz/pixmap.c" -o "$dir/pixmap.o" \
    || { echo "ASM TIMING: pixmap.c failed"; return 1; }
  $CC -c "$SRC/source/fitz/fitz-asm/fz_slut_arm.S" -o "$dir/fz_slut_arm.o" \
    || { echo "ASM TIMING: fz_slut_arm.S failed"; return 1; }
  rm -f "$OUT/libmupdf_asm_timing.a"
  cp "$OUT/libmupdf.a" "$OUT/libmupdf_asm_timing.a"
  $AR rcsD "$OUT/libmupdf_asm_timing.a" "$dir/pixmap.o" "$dir/fz_slut_arm.o"
  cp "$OUT/libmupdf_asm_timing.a" "$ROOT/lib/libmupdf_asm_timing.a"
  echo "== timing libraries =="
  ls -l "$ROOT/lib/libmupdf_timing.a" "$ROOT/lib/libmupdf_asm_timing.a"
  md5sum "$ROOT/lib/libmupdf_timing.a" "$ROOT/lib/libmupdf_asm_timing.a"
}


# --- openjpeg CE patches (idempotent; applied to the submodule tree) ---
OPJ="$SRC/thirdparty/openjpeg"
for p in "$ROOT"/build-scripts/patches/openjpeg/*.patch; do
    [ -e "$p" ] || continue
    if git -C "$OPJ" apply --check "$p" 2>/dev/null; then
        git -C "$OPJ" apply "$p" && echo "applied openjpeg patch: $(basename "$p")"
    elif patch -d "$OPJ" -p1 --dry-run -s < "$p" 2>/dev/null; then
        patch -d "$OPJ" -p1 -s < "$p" && echo "applied openjpeg patch (patch): $(basename "$p")"
    else
        echo "openjpeg patch already applied or not applicable: $(basename "$p")"
    fi
done

# --- feature configuration: a PDF viewer, nothing else ---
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
 -DTOFU_CJK_EXT
 -DTOFU_SIL
 -DHAVE_STDINT_H
 -DHAVE_LCMS2MT
 -DLCMS2MT_PREFIX=lcms2mt_
 -DSHARE_JPEG
 -DHAVE_OBJCOPY
 -DNDEBUG
 -DFZ_SMALL_DEVICE=1 -DFZ_JPX_TIMING=1 -DFZ_OPJ_DWT_TIMING=1
"

INC="-I$ROOT/compat
 -I$ROOT/build-scripts/openjpeg
 -I$SRC/include
 -I$SRC/source
 -I$SRC/thirdparty/jbig2dec
 -I$SRC/thirdparty/openjpeg/src/lib/openjp2
 -I$SRC/thirdparty/lcms2/include
 -I/usr/arm-mingw32ce/include/freetype2"

# openjpeg build options, identical to MuPDF's Makelists:
#  OPJ_STATIC       - on _WIN32, use the static-library API macros instead of
#                     __declspec(dllimport) (which also selects __stdcall).
#  MUTEX_pthread=0  - compile thread.c with the no-thread stub (Makelists
#                     uses the same; the Win32 thread backend is not used).
# The OPJ_HAVE_* feature macros come from the generated
# build-scripts/openjpeg/opj_config_private.h, not from -D on the command
# line (see 0003-openjpeg-generated-config-include.patch).
OPENJPEG_DEFS="-DOPJ_STATIC -DMUTEX_pthread=0"
# openjpeg is the hottest code on ARMv4T (9/7 DWT + T1).  -O3/-funroll-loops
# give ~1.25-1.35x on x86 with *bit-identical* decode output (verified by
# hashing all component samples at rf=0,1,2 against -O2), and -fno-math-errno
# removes errno handling from the soft-float calls on ARM.  The rest of the
# library stays at -O2.
# FZ_OPJ_DWT_FIXED selects the Q8 fixed point 9/7 inverse DWT on __arm__
# (see dwt.c).  It changes the decoded samples by at most 1 LSB per
# component (PSNR 52-66 dB, Linux verification); on ARMv4T it avoids the
# soft-float lifting.  Undefine it to get the original float path.
OPENJPEG_OPT=${OPENJPEG_OPT:-"-O3 -funroll-loops -fno-math-errno -DFZ_OPJ_DWT_FIXED=1"}

# EXTRA_CFLAGS lets A/B variant libraries be built without editing this
# script, e.g.:
#   EXTRA_CFLAGS=-DFZ_PDF_NO_CONTENTS_CACHE=1  (display list cache off)
#   EXTRA_CFLAGS=-DFZ_JPX_SCALE_UP=1           (JPX: expand instead of l2)
#   OPENJPEG_OPT="-O2 -DFZ_OPJ_DWT_FIXED=1"    (openjpeg -O2)
EXTRA_CFLAGS=${EXTRA_CFLAGS:-}
CFLAGS="-std=gnu11 -O2 -fno-strict-aliasing -fsigned-char -Wno-implicit-function-declaration -Wno-pointer-sign $EXTRA_CFLAGS $DEFS $INC"

# --- third-party sources (same file lists as Makelists / Makethird) ---
THIRD_SRC="
 thirdparty/jbig2dec/jbig2.c
 thirdparty/jbig2dec/jbig2_arith.c
 thirdparty/jbig2dec/jbig2_arith_iaid.c
 thirdparty/jbig2dec/jbig2_arith_int.c
 thirdparty/jbig2dec/jbig2_generic.c
 thirdparty/jbig2dec/jbig2_halftone.c
 thirdparty/jbig2dec/jbig2_huffman.c
 thirdparty/jbig2dec/jbig2_hufftab.c
 thirdparty/jbig2dec/jbig2_image.c
 thirdparty/jbig2dec/jbig2_mmr.c
 thirdparty/jbig2dec/jbig2_page.c
 thirdparty/jbig2dec/jbig2_refinement.c
 thirdparty/jbig2dec/jbig2_segment.c
 thirdparty/jbig2dec/jbig2_symbol_dict.c
 thirdparty/jbig2dec/jbig2_text.c
"

# openjpeg and lcms2 use the amalgamation-free upstream trees; compile via wildcard below.

build_one() {
  # $1 = source path relative to $SRC, $2 = extra cflags, $3 = obj subdir tag
  local rel=$1 extra=${2:-} tag=${3:-core}
  local base obj flags stamp
  base=$(basename "$rel" .c)
  obj="$OUT/obj/$tag/${base}.o"
  mkdir -p "$OUT/obj/$tag"
  # Changing flags for a tag forces a rebuild of that tag only.
  flags=$(printf '%s' "$CC $CFLAGS $DEFS $extra" | cksum | tr -d ' ')
  stamp="$OUT/obj/$tag/.flags"
  if [ ! -f "$stamp" ] || [ "$(cat "$stamp")" != "$flags" ]; then
    rm -f "$OUT/obj/$tag"/*.o
    printf '%s' "$flags" > "$stamp"
  fi
  # Skip when the object is newer than the source and no public header changed.
  if [ -f "$obj" ] && [ "$obj" -nt "$SRC/$rel" ] &&      [ -z "$(find "$SRC/include" -name '*.h' -newer "$obj" -print -quit 2>/dev/null)" ]; then
    return 0
  fi
  if $CC $CFLAGS $extra -c "$SRC/$rel" -o "$obj" 2>"$OUT/log/$tag-${base}.err"; then
    return 0
  else
    echo "$rel" >> "$OUT/fail-$tag.txt"
    return 1
  fi
}

export -f build_one
export SRC OUT CC CFLAGS OPENJPEG_DEFS OPENJPEG_OPT

rm -f "$OUT"/fail-*.txt

# --- make-driven build (incremental, header dependencies via -MMD) ---
if [ "${USE_MAKE:-1}" = 1 ]; then
  # Per-group flag stamps: a core-only flag must not rebuild thirdparty.
  CORE_HASH=$(printf '%s' "$CC -std=gnu11 -O2 -fno-strict-aliasing -fsigned-char $EXTRA_CFLAGS $DEFS $INC" | cksum | tr -d ' ')
  THIRD_HASH=$(printf '%s' "$CC -std=gnu11 -O2 -fno-strict-aliasing -fsigned-char $DEFS $INC $OPENJPEG_DEFS $OPENJPEG_OPT" | cksum | tr -d ' ')
  CORE_STAMP="$OUT/.ceflags-core"
  THIRD_STAMP="$OUT/.ceflags-third"
  if [ ! -f "$CORE_STAMP" ] || [ "$(cat "$CORE_STAMP")" != "$CORE_HASH" ]; then
    echo "== core flags changed: clean core =="
    rm -rf "$OUT/obj/core" "$OUT/obj/compat-ce_errno.o" "$OUT/obj/compat-ce_shim.o"
    printf '%s' "$CORE_HASH" > "$CORE_STAMP"
  fi
  if [ ! -f "$THIRD_STAMP" ] || [ "$(cat "$THIRD_STAMP")" != "$THIRD_HASH" ]; then
    echo "== thirdparty flags changed: clean thirdparty =="
    rm -rf "$OUT/obj/jbig2dec" "$OUT/obj/lcms2" "$OUT/obj/openjpeg" "$OUT/obj/third"
    printf '%s' "$THIRD_HASH" > "$THIRD_STAMP"
  fi
  echo "== make =="
  make -f "$ROOT/build-scripts/ce.mk" -j"$JOBS" \
    SRC="$SRC" ROOT="$ROOT" OUT="$OUT" CC="$CC" AR="$AR" \
    CE_DEFS="$(echo $DEFS)" CE_INC="$(echo $INC)" EXTRA_CFLAGS="$EXTRA_CFLAGS" \
    OPENJPEG_DEFS="$OPENJPEG_DEFS" OPENJPEG_OPT="$OPENJPEG_OPT" \
    || { echo "MAKE FAILED"; exit 1; }
  mkdir -p "$ROOT/lib"
  cp "$OUT/libmupdf.a" "$ROOT/lib/libmupdf_timing.a"
  ls -l "$OUT/libmupdf.a" "$ROOT/lib/libmupdf.a"
  build_asm_timing_lib
  exit 0
fi

echo "== thirdparty: jbig2dec / openjpeg / lcms2 =="
printf '%s\n' $THIRD_SRC > "$OUT/third.txt"
# Use the same file list as Makelists OPENJPEG_SRC: the index managers,
# bench/test programs and the standalone malloc/clock shims are not part of
# the library. opj_malloc.c must be excluded because MuPDF's load-jpx.c
# provides the fz_opj_malloc() family (otherwise two archive members define
# the same symbols).
( cd "$SRC" && find thirdparty/openjpeg/src/lib/openjp2 -maxdepth 1 -name '*.c' \
    ! -name 'bench_dwt.c' ! -name 'test_sparse_array.c' \
    ! -name 'cidx_manager.c' ! -name 'tpix_manager.c' ! -name 'thix_manager.c' \
    ! -name 'ppix_manager.c' ! -name 'phix_manager.c' \
    ! -name 'opj_malloc.c' ! -name 'opj_clock.c' \
    ! -name 't1_generate_luts.c' ! -name 't1_ht_generate_luts.c' ) >> "$OUT/third.txt"
( cd "$SRC" && find thirdparty/lcms2/src -maxdepth 1 -name '*.c' ) >> "$OUT/third.txt"

# jbig2dec needs the memento disable + stdint
xargs -a "$OUT/third.txt" -P "$JOBS" -I{} bash -c \
  'f=$1; case $f in *jbig2dec*) extra="-Wno-shadow";; *lcms2*) extra="-DHAVE_LCMS2MT -DLCMS2MT_PREFIX=lcms2mt_";; *openjpeg*) extra="$OPENJPEG_DEFS $OPENJPEG_OPT";; *) extra="";; esac; build_one "$f" "$extra" third' _ {}

# errno storage shim (see compat/ce_errno.c)
$CC $CFLAGS -c "$ROOT/compat/ce_errno.c" -o "$OUT/obj/compat-ce_errno.o"
$CC $CFLAGS -c "$ROOT/compat/ce_shim.c" -o "$OUT/obj/compat-ce_shim.o"

echo "== mupdf core (source/fitz, source/pdf) =="
# jmemcust.c is only used with the bundled libjpeg; the sysroot libjpeg.a is used
# instead, so its internal jinclude.h is not available and not needed.
( cd "$SRC" && ls source/fitz/*.c source/pdf/*.c | grep -v "source/fitz/jmemcust.c" ) > "$OUT/core.txt"
xargs -a "$OUT/core.txt" -P "$JOBS" -I{} bash -c 'build_one "$1" "" core' _ {}

echo
echo "thirdparty failures: $(wc -l < "$OUT/fail-third.txt" 2>/dev/null || echo 0)"
echo "core failures:       $(wc -l < "$OUT/fail-core.txt" 2>/dev/null || echo 0)"

# --- fonts, embedded as binary objects (ld -r -b binary), see Makefile:254 ---
if [ "${FONTS:-yes}" = yes ]; then
  echo "== fonts =="
  FONTS=""
  FONTS+=" $(ls "$SRC"/resources/fonts/urw/*.cff)"
  FONTS+=" $SRC/resources/fonts/droid/DroidSansFallback.ttf"
  FONTS+=" $(ls "$SRC"/resources/fonts/noto/*.otf "$SRC"/resources/fonts/noto/*.ttf)"
  for f in $FONTS; do
    rel=${f#$SRC/}
    o="$OUT/obj/fonts/$(echo "$rel" | tr '/' '_').o"
    mkdir -p "$OUT/obj/fonts"
    ( cd "$SRC" && arm-mingw32ce-ld -r -b binary -o "$o" "$rel" ) || echo "FONTFAIL $rel"
  done
fi

echo "== ar =="
find "$OUT/obj" -name '*.o' | LC_ALL=C sort > "$OUT/objects.txt"
rm -f "$OUT/libmupdf.a"
$AR rcsD "$OUT/libmupdf.a" $(cat "$OUT/objects.txt")
mkdir -p "$ROOT/lib"
cp "$OUT/libmupdf.a" "$ROOT/lib/libmupdf_timing.a"
ls -l "$OUT/libmupdf.a" "$ROOT/lib/libmupdf.a"
build_asm_timing_lib
