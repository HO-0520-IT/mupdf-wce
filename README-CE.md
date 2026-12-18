# mupdf-wce

MuPDF 1.28.6 fork with a Windows CE 6.0 / ARMv4I port.

## Changes on top of upstream

- `FZ_SMALL_DEVICE` build configuration (PDF only)
- CMYK / spot-colour conversion LUT (kpos table, ARMv4T kernel)
- JPEG2000 (openjpeg) CE patches, including the fixed-point DWT step fix
- CE-friendly random source (no CryptoAPI)
- Render instrumentation and timing hooks
- `build-scripts/` for cross-building the static libraries with CeGCC 9.3.0

## Build

Requirements: CeGCC 9.3.0 (`arm-mingw32ce-*`) and the required submodules.

```
git submodule update --init --depth 1 \
    thirdparty/jbig2dec thirdparty/lcms2 thirdparty/openjpeg
JOBS=16 ./build-scripts/build-ce.sh
```

Outputs `lib/libmupdf.a` and `lib/libmupdf_asm.a`.

Expected checksums (see `LIBS.lock` in the cePDF repository):

| file | md5 |
|---|---|
| libmupdf.a | b180a383e8f70417efa29636a81d7894 |
| libmupdf_asm.a | e81d99020895150b93cec8dfc8878f72 |

## CI

`.github/workflows/build.yml` uses `ghcr.io/enlyze/windows-ce-build-environment-arm`.
