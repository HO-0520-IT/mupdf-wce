#!/bin/sh
# verify-openjpeg-linux.sh -- host-side sanity check for the openjpeg
# configuration used by the Windows CE build.
#
# It compiles a standalone decoder from the *same* MuPDF 1.28.6 openjpeg
# sources, with the *same* generated opj_config_private.h and the *same*
# -DOPJ_STATIC / -DMUTEX_pthread=0 flags as build-ce.sh, then decodes the
# given JP2/J2K file. If this works on Linux x86, the configuration is not
# the reason for any CE-only failure.
#
# usage: ./verify-openjpeg-linux.sh /path/to/file.jp2 [reduce]
#
# How to obtain the JP2 from marvera_catalog.pdf (object 45, the CMYK
# 1404x2006 image that failed on CE):
#   mutool show -b -e marvera_catalog.pdf 45 > /tmp/obj45.jpx
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${MUPDF_SRC:-$ROOT/src/mupdf-1.28.6-source}
CONF=$ROOT/build-scripts/openjpeg
OPENJP2=$SRC/thirdparty/openjpeg/src/lib/openjp2
OUT=${TMPDIR:-/tmp}/mupdf-openjpeg-verify
CC=${CC:-cc}

[ -f "$1" ] || { echo "usage: $0 file.jp2 [reduce]" >&2; exit 2; }

# 1. The committed header must match the generator output.
"$CONF/gen-opj-config.sh" --check

# 2. Apply the local source patches (idempotent), same as build-ce.sh.
for p in "$ROOT"/build-scripts/patches/*.patch; do
	[ -e "$p" ] || continue
	if ( cd "$SRC" && patch -p1 -N --forward --silent --dry-run < "$p" >/dev/null 2>&1 ); then
		( cd "$SRC" && patch -p1 --silent < "$p" )
		echo "applied $(basename "$p")"
	fi
done

# 3. Same source list as MuPDF's OPENJPEG_SRC (plus opj_malloc.c, which
#    MuPDF replaces with fz_opj_* in libmupdf.a; the standalone decoder
#    needs openjpeg's own allocator).
SRCS=$(cd "$OPENJP2" && ls *.c | grep -v -E '^(bench_dwt|test_sparse_array|.*_manager|t1_generate_luts|t1_ht_generate_luts|opj_clock)\.c$')

mkdir -p "$OUT"
# shellcheck disable=SC2086
$CC -std=gnu11 -O2 -fno-strict-aliasing \
	-I"$CONF" -I"$OPENJP2" \
	-DOPJ_STATIC -DMUTEX_pthread=0 -DDONT_OPJ_RENAME_SYMBOLS \
	-o "$OUT/jpxdec" "$CONF/jpxdec.c" $(for s in $SRCS; do printf '%s ' "$OPENJP2/$s"; done) \
	-lm
echo "built $OUT/jpxdec"
echo "--- decode $1 ${2:-0}"
"$OUT/jpxdec" "$1" ${2:-0}
