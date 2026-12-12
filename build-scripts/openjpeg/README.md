# openjpeg configuration for the MuPDF 1.28.6 / Windows CE build

This directory replaces the vendored `opj_config_private.h` for the cegcc
build.  Upstream openjpeg does **not** ship `opj_config_private.h` in its
source tree: CMake generates it (from `opj_config_private.h.cmake.in`) into
the build directory and compiles with `-I<builddir> -I<srcdir>`.

MuPDF's vendored tree ships a *pre-generated* copy with every `OPJ_HAVE_*`
commented out, and `opj_includes.h` used to include it with `"..."`, so a
wildcard compile (`find ... -name '*.c'`) always picked that file.  MuPDF's
own `Makelists` compensates by adding `-DOPJ_HAVE_STDINT_H
-DOPJ_HAVE_INTTYPES_H` on the command line, but our earlier CE build neither
generated a config nor passed those flags to openjpeg: the configuration was
simply whatever the vendored file said (`all features off`).

This is a build hygiene problem, not the cause of the CE JPX failure (that
was memory; see `report.md` §9).  It is fixed here so that the openjpeg
configuration is explicit, reproducible and identical on Linux and CE.

## Files

| file | role |
|---|---|
| `opj_config_private.h.in` | verbatim copy of upstream `opj_config_private.h.cmake.in` |
| `cegcc.vars` | CMake variable values for the cegcc / WinCE target |
| `gen-opj-config.sh` | CMake `configure_file()` substitute; no CMake required |
| `opj_config_private.h` | **generated**, committed so the build is reproducible |
| `jpxdec.c` | standalone decoder used by the Linux verifier |
| `../../verify-openjpeg-linux.sh` | builds `jpxdec` with the same sources/config |

`build-ce.sh` runs `gen-opj-config.sh --check` first and fails if the checked
in header is stale.  Regenerate with:

```sh
mupdf/build-scripts/openjpeg/gen-opj-config.sh
```

## Source patch

`patches/0003-openjpeg-generated-config-include.patch` changes both
`opj_includes.h` and `cio.h` from `#include "opj_config_private.h"` to
`#include <opj_config_private.h>`, so the `-I` order decides exactly like the
CMake build.  `build-ce.sh` puts this directory before
`thirdparty/openjpeg/src/lib/openjp2`.  MuPDF's own make does not add this
directory, so it still finds the vendored copy (unchanged behavior).

## Which macros matter

Only these `OPJ_HAVE_*` macros are referenced by openjpeg 2.5.x code:

| macro | used by | CE value | why |
|---|---|---|---|
| `OPJ_HAVE_FSEEKO` | `opj_includes.h` (fseek/ftell mapping) | **off** | cegcc has no `fseeko`; MuPDF decodes from memory via `fz_opj_stream_*`, so openjpeg's file streams are unused |
| `OPJ_HAVE_MALLOC_H` | `opj_malloc.c` | **on** | `<malloc.h>` exists on cegcc; only relevant together with `OPJ_HAVE_MEMALIGN`, which is off |
| `OPJ_HAVE_ALIGNED_ALLOC` / `OPJ_HAVE__ALIGNED_MALLOC` / `OPJ_HAVE_MEMALIGN` / `OPJ_HAVE_POSIX_MEMALIGN` | `opj_malloc.c` | **off** | not available in the CE CRT; MuPDF replaces openjpeg's allocator with `fz_opj_*` anyway (and `opj_malloc.c` is excluded from `libmupdf.a`) |
| `OPJ_BIG_ENDIAN` | endian handling | **off** | ARM and x86 are little endian |

`OPJ_HAVE_STDINT_H` and `OPJ_HAVE_INTTYPES_H` appear in MuPDF's `Makelists`
but are **not present in the upstream CMake template and are not referenced
anywhere in openjpeg 2.5.x** (`opj_includes.h` includes `<stdint.h>` and
`<inttypes.h>` unconditionally).  They are therefore not generated here;
passing them as `-D` has no effect on the resulting code.  They are kept in
`cegcc.vars` for documentation and for older openjpeg trees.

## Command-line options (identical to Makelists)

`OPJ_STATIC` and `MUTEX_pthread=0` are build options rather than feature
probes, so they stay on the compiler command line (as in MuPDF's Makelists):

- `OPJ_STATIC`: without it, `_WIN32` builds make `OPJ_API` a
  `__declspec(dllimport)` and `OPJ_CALLCONV` `__stdcall`.  A static library
  must not do that.
- `MUTEX_pthread=0`: `thread.c` selects its backend with
  `#ifdef MUTEX_win32` / `#elif MUTEX_pthread`; with both off it compiles the
  no-thread stub.  Makelists passes the same define.

## Source file list

`build-ce.sh` compiles exactly the 20 files of `Makelists`' `OPENJPEG_SRC`.
The wildcard build also picked up (and sometimes failed on) non-library
files: `bench_dwt.c`, `test_sparse_array.c`, `cidx_manager.c`,
`tpix_manager.c`, `thix_manager.c`, `ppix_manager.c`, `phix_manager.c`,
`t1_generate_luts.c`, `t1_ht_generate_luts.c`, and the standalone
`opj_malloc.c`/`opj_clock.c`.  `opj_malloc.c` must be excluded: MuPDF's
`load-jpx.c` provides `fz_opj_malloc()` and friends, so including it would
define the same symbols in two archive members.

## Host verification

```sh
# 1. Extract the failing image from the PDF
mutool show -b -e marvera_catalog.pdf 45 > /tmp/obj45.jpx

# 2. Same sources + same generated config + same flags, natively on Linux
mupdf/build-scripts/verify-openjpeg-linux.sh /tmp/obj45.jpx
# -> header: 1404x2006 comps=4 / decoded: 1404x2006 comps=4 / OK
```

The script also applies the patches idempotently and verifies that
`opj_config_private.h` matches the generator output.  The CE build uses the
same header and the same source list (minus `opj_malloc.c`, replaced by
`fz_opj_*`), so a configuration difference can be excluded when comparing
the two platforms.
