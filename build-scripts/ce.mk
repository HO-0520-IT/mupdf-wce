# Windows CE (arm-mingw32ce) build of the PDF-only MuPDF library.
# Driven by build-ce.sh, which patches the tree, generates the openjpeg
# config, sets the variables below and then runs:
#     make -f build-scripts/ce.mk -j$JOBS
# Incremental rebuilds are handled by make: objects are only remade when the
# source, an included header (-MMD -MP dependency files) or the flags change.

SRC  ?= ../src/mupdf-1.28.6-source
ROOT ?= ..
OUT  ?= ../build/ce
CC   ?= arm-mingw32ce-gcc
AR   ?= arm-mingw32ce-ar

CE_DEFS ?=
CE_INC  ?=
EXTRA_CFLAGS ?=
OPENJPEG_DEFS ?= -DOPJ_STATIC -DMUTEX_pthread=0
OPENJPEG_OPT  ?= -O3 -funroll-loops -fno-math-errno -DFZ_OPJ_DWT_FIXED=1

CE_BASE_CFLAGS := -std=gnu11 -O2 -fno-strict-aliasing -fsigned-char \
                  -Wno-implicit-function-declaration -Wno-pointer-sign -MMD -MP
# EXTRA_CFLAGS is for MuPDF core/PDF experiments; third-party libraries must
# not be rebuilt just because a core-only flag changed.
CE_CFLAGS_CORE  := $(CE_BASE_CFLAGS) $(EXTRA_CFLAGS) $(CE_DEFS) $(CE_INC)
CE_CFLAGS_THIRD := $(CE_BASE_CFLAGS) $(CE_DEFS) $(CE_INC)
CE_CFLAGS := $(CE_CFLAGS_CORE)

OBJ := $(OUT)/obj
CORE_OBJ    := $(OBJ)/core
JBIG2_OBJ   := $(OBJ)/jbig2dec
OPENJPEG_OBJ:= $(OBJ)/openjpeg
LCMS_OBJ    := $(OBJ)/lcms2

CORE_SRC := $(wildcard $(SRC)/source/fitz/*.c) $(wildcard $(SRC)/source/pdf/*.c)
CORE_SRC := $(filter-out $(SRC)/source/fitz/jmemcust.c,$(CORE_SRC))
JBIG2_SRC    := $(wildcard $(SRC)/thirdparty/jbig2dec/*.c)
LCMS_SRC     := $(wildcard $(SRC)/thirdparty/lcms2/src/*.c)
OPENJPEG_SRC := $(filter-out $(SRC)/thirdparty/openjpeg/src/lib/openjp2/bench_dwt.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/test_sparse_array.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/cidx_manager.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/tpix_manager.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/thix_manager.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/ppix_manager.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/phix_manager.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/opj_malloc.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/opj_clock.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/t1_generate_luts.c \
                             $(SRC)/thirdparty/openjpeg/src/lib/openjp2/t1_ht_generate_luts.c, \
                             $(wildcard $(SRC)/thirdparty/openjpeg/src/lib/openjp2/*.c))

CORE_O    := $(patsubst $(SRC)/source/%.c,$(CORE_OBJ)/%.o,$(CORE_SRC))
JBIG2_O   := $(patsubst $(SRC)/thirdparty/jbig2dec/%.c,$(JBIG2_OBJ)/%.o,$(JBIG2_SRC))
LCMS_O    := $(patsubst $(SRC)/thirdparty/lcms2/src/%.c,$(LCMS_OBJ)/%.o,$(LCMS_SRC))
OPENJPEG_O:= $(patsubst $(SRC)/thirdparty/openjpeg/src/lib/openjp2/%.c,$(OPENJPEG_OBJ)/%.o,$(OPENJPEG_SRC))

FONT_SRC := $(wildcard $(SRC)/resources/fonts/urw/*.cff) \
            $(SRC)/resources/fonts/droid/DroidSansFallback.ttf \
            $(wildcard $(SRC)/resources/fonts/noto/*.otf) \
            $(wildcard $(SRC)/resources/fonts/noto/*.ttf)
FONT_O := $(patsubst $(SRC)/%,$(OBJ)/fonts/%.o,$(FONT_SRC))

COMPAT_O := $(OBJ)/compat-ce_errno.o $(OBJ)/compat-ce_shim.o

ALL_O := $(CORE_O) $(JBIG2_O) $(LCMS_O) $(OPENJPEG_O) $(FONT_O) $(COMPAT_O)
LIB := $(OUT)/libmupdf.a

# --- ARM kernel variant ------------------------------------------------
# The CMYK->BGR lookup kernel (source/fitz/fitz-asm/fz_slut_arm.S) is only
# used when pixmap.c is compiled with FZ_CONVERT_ASM, so the kernel library
# is the same archive with one replacement object plus the kernel itself.
# libmupdf.a stays exactly as before; nothing links the assembly unless
# libmupdf_asm.a is chosen.
ASM_OBJ  := $(OBJ)/asm
ASM_DEFS := -DFZ_CONVERT_ASM=1
ASM_O    := $(ASM_OBJ)/fitz/pixmap.o $(ASM_OBJ)/fitz/fz_slut_arm.o
LIB_ASM  := $(OUT)/libmupdf_asm.a
ASM_ALL_O := $(patsubst $(CORE_OBJ)/fitz/pixmap.o,$(ASM_OBJ)/fitz/pixmap.o,$(ALL_O)) \
             $(ASM_OBJ)/fitz/fz_slut_arm.o

all: $(LIB) $(LIB_ASM)

$(LIB): $(ALL_O)
	@mkdir -p $(dir $@)
	@rm -f $@
	$(AR) rcsD $@ $(ALL_O)

$(LIB_ASM): $(ASM_ALL_O)
	@mkdir -p $(dir $@)
	@rm -f $@
	$(AR) rcsD $@ $(ASM_ALL_O)

$(ASM_OBJ)/fitz/pixmap.o: $(SRC)/source/fitz/pixmap.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS) $(ASM_DEFS) -c $< -o $@

$(ASM_OBJ)/fitz/fz_slut_arm.o: $(SRC)/source/fitz/fitz-asm/fz_slut_arm.S
	@mkdir -p $(dir $@)
	$(CC) -c $< -o $@

# --- core (source/fitz/*.c, source/pdf/*.c are unique basenames) ---
$(CORE_OBJ)/fitz/%.o: $(SRC)/source/fitz/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS) -c $< -o $@

$(CORE_OBJ)/pdf/%.o: $(SRC)/source/pdf/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS) -c $< -o $@

# --- third party ---
$(JBIG2_OBJ)/%.o: $(SRC)/thirdparty/jbig2dec/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS_THIRD) -Wno-shadow -include stdbool.h -c $< -o $@

$(LCMS_OBJ)/%.o: $(SRC)/thirdparty/lcms2/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS_THIRD) -DHAVE_LCMS2MT -DLCMS2MT_PREFIX=lcms2mt_ -c $< -o $@

$(OPENJPEG_OBJ)/%.o: $(SRC)/thirdparty/openjpeg/src/lib/openjp2/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS_THIRD) $(OPENJPEG_DEFS) $(OPENJPEG_OPT) -c $< -o $@

# --- compat ---
$(OBJ)/compat-%.o: $(ROOT)/compat/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CE_CFLAGS) -c $< -o $@

# --- fonts embedded as binary objects ---
$(OBJ)/fonts/%.o: $(SRC)/%
	@mkdir -p $(dir $@)
	cd $(SRC) && arm-mingw32ce-ld -r -b binary -o $(abspath $@) $(patsubst $(SRC)/%,%,$<)

clean:
	rm -rf $(OBJ) $(LIB) $(LIB_ASM)

-include $(ALL_O:.o=.d) $(ASM_ALL_O:.o=.d)

.PHONY: all clean
