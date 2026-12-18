// Copyright (C) 2004-2025 Artifex Software, Inc.
//
// This file is part of MuPDF.
//
// MuPDF is free software: you can redistribute it and/or modify it under the
// terms of the GNU Affero General Public License as published by the Free
// Software Foundation, either version 3 of the License, or (at your option)
// any later version.
//
// MuPDF is distributed in the hope that it will be useful, but WITHOUT ANY
// WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
// FOR A PARTICULAR PURPOSE. See the GNU Affero General Public License for more
// details.
//
// You should have received a copy of the GNU Affero General Public License
// along with MuPDF. If not, see <https://www.gnu.org/licenses/agpl-3.0.en.html>
//
// Alternative licensing terms are available from the licensor.
// For commercial licensing, see <https://www.artifex.com/> or contact
// Artifex Software, Inc., 39 Mesa Street, Suite 108A, San Francisco,
// CA 94129, USA, for further information.

#include "mupdf/fitz.h"
#ifdef FZ_JPX_AUTO
#include <math.h>
#endif

#include "pixmap-imp.h"

#include <assert.h>
#include <string.h>

#ifdef FZ_JPX_TIMING
#ifdef _WIN32
#include <windows.h>
#define JPX_NOW_MS() ((double)GetTickCount())
#else
#include <time.h>
#define JPX_NOW_MS() ((double)clock() * 1000.0 / CLOCKS_PER_SEC)
#endif
#endif

/* Approximate openjpeg component-buffer budget. 1404x2006 CMYK at full
 * resolution needs ~45MB; 1/2 needs ~11.3MB. Override for diagnostics. */
#ifndef FZ_JPX_MEM_BUDGET
#define FZ_JPX_MEM_BUDGET (16u << 20)
#endif

/* Decode down to half the requested resolution and let the draw device scale
 * back up: the 9/7 IDWT, T1 and the component copy all shrink by 4x, which is
 * the difference between ~3 s and ~0.9 s for a full-page scan on ARMv4T.
 * Define FZ_JPX_L2_STRICT to require decoding at (or above) the requested
 * size. */
#ifdef FZ_SMALL_DEVICE
#define FZ_JPX_L2_UPSCALE 1
#endif

/* Never decode an image finer than this resolution level.  The page is shown
 * at 50% by default, so decoding at level 2 (1/4 linear) and scaling up keeps
 * zoom changes cheap: without it 100% re-decodes the whole picture at level 1
 * (4x the pixels) while 150% stays at level 2, which made 100% an outlier.
 * Define FZ_JPX_L2_STRICT to let the zoom pick the level. */
#ifdef FZ_SMALL_DEVICE
#define FZ_JPX_L2_MAX 2
#endif

#if FZ_ENABLE_JPX

static void
jpx_ycc_to_rgb(fz_context *ctx, fz_pixmap *pix, int cbsign, int crsign)
{
	int w = pix->w;
	int h = pix->h;
	int stride = pix->stride;
	int x, y;

	for (y = 0; y < h; y++)
	{
		unsigned char * row = &pix->samples[stride * y];
		for (x = 0; x < w; x++)
		{
			int ycc[3];
			ycc[0] = row[x * 3 + 0];
			ycc[1] = row[x * 3 + 1];
			ycc[2] = row[x * 3 + 2];

			/* consciously skip Y */
			if (cbsign)
				ycc[1] -= 128;
			if (crsign)
				ycc[2] -= 128;

			row[x * 3 + 0] = fz_clampi(ycc[0] + 1.402f * ycc[2], 0, 255);
			row[x * 3 + 1] = fz_clampi(ycc[0] - 0.34413f * ycc[1] - 0.71414f * ycc[2], 0, 255);
			row[x * 3 + 2] = fz_clampi(ycc[0] + 1.772f * ycc[1], 0, 255);
		}
	}
}

#include <openjpeg.h>

typedef struct
{
	int width;
	int height;
	fz_colorspace *cs;
	int xres;
	int yres;
} fz_jpxd;

typedef struct
{
	const unsigned char *data;
	OPJ_SIZE_T size;
	OPJ_SIZE_T pos;
} stream_block;

/* OpenJPEG does not provide a safe mechanism to intercept
 * allocations. In the latest version all allocations go
 * though opj_malloc etc, but no context is passed around.
 *
 * In order to ensure that allocations throughout mupdf
 * are done consistently, we implement opj_malloc etc as
 * functions that call down to fz_malloc etc. These
 * require context variables, so we lock and unlock around
 * calls to openjpeg. Any attempt to call through
 * without setting these will be detected.
 *
 * It is therefore vital that any fz_lock/fz_unlock
 * handlers are shared between all the fz_contexts in
 * use at a time.
 */

/* Potentially we can write different versions
 * of get_context and set_context for different
 * threading systems.
 */

static fz_context *fz_opj_secret = NULL;

static void set_opj_context(fz_context *ctx)
{
	fz_opj_secret = ctx;
}

static fz_context *get_opj_context(void)
{
	return fz_opj_secret;
}

void fz_opj_lock(fz_context *ctx)
{
	fz_ft_lock(ctx);

	set_opj_context(ctx);
}

void fz_opj_unlock(fz_context *ctx)
{
	set_opj_context(NULL);

	fz_ft_unlock(ctx);
}

void *fz_opj_malloc(size_t size)
{
	fz_context *ctx = get_opj_context();

	assert(ctx != NULL);

	return Memento_label(fz_malloc_no_throw(ctx, size), "fz_opj_malloc");
}

void *fz_opj_calloc(size_t n, size_t size)
{
	fz_context *ctx = get_opj_context();

	assert(ctx != NULL);

	return fz_calloc_no_throw(ctx, n, size);
}

void *fz_opj_realloc(void *ptr, size_t size)
{
	fz_context *ctx = get_opj_context();

	assert(ctx != NULL);

	return fz_realloc_no_throw(ctx, ptr, size);
}

void fz_opj_free(void *ptr)
{
	fz_context *ctx = get_opj_context();

	assert(ctx != NULL);

	fz_free(ctx, ptr);
}

static void * fz_opj_aligned_malloc_n(size_t alignment, size_t size)
{
	uint8_t *ptr;
	size_t off;

	if (size == 0)
		return NULL;

	size += alignment + sizeof(uint8_t);
	ptr = fz_opj_malloc(size);
	if (ptr == NULL)
		return NULL;
	off = alignment-(((int)(intptr_t)ptr) & (alignment - 1));
	ptr[off-1] = (uint8_t)off;
	return ptr + off;
}

void * fz_opj_aligned_malloc(size_t size)
{
	return fz_opj_aligned_malloc_n(16, size);
}

void * fz_opj_aligned_32_malloc(size_t size)
{
	return fz_opj_aligned_malloc_n(32, size);
}

void fz_opj_aligned_free(void* ptr_)
{
	uint8_t *ptr = (uint8_t *)ptr_;
	uint8_t off;
	if (ptr == NULL)
		return;

	off = ptr[-1];
	fz_opj_free((void *)(((unsigned char *)ptr) - off));
}

#if 0
/* UNUSED currently, and moderately tricky, so deferred until required */
void * fz_opj_aligned_realloc(void *ptr, size_t size)
{
	return fz_opj_realloc(ptr, size);
}
#endif

static void fz_opj_error_callback(const char *msg, void *client_data)
{
	fz_context *ctx = (fz_context *)client_data;
	// strlen-1 to trim trailing newline
	fz_warn(ctx, "openjpeg error: %.*s", (int) strlen(msg)-1, msg);
}

static void fz_opj_warning_callback(const char *msg, void *client_data)
{
	fz_context *ctx = (fz_context *)client_data;
	// strlen-1 to trim trailing newline
	fz_warn(ctx, "openjpeg warning: %.*s", (int) strlen(msg)-1, msg);
}

static void fz_opj_info_callback(const char *msg, void *client_data)
{
#if 0
	fz_context *ctx = (fz_context *)client_data;
	// strlen-1 to trim trailing newline
	fz_warn(ctx, "openjpeg info: %.*s", (int) strlen(msg)-1, msg);
#endif
}

static OPJ_SIZE_T fz_opj_stream_read(void * p_buffer, OPJ_SIZE_T p_nb_bytes, void * p_user_data)
{
	stream_block *sb = (stream_block *)p_user_data;
	OPJ_SIZE_T len;

	len = sb->size - sb->pos;
	if (len == 0)
		return (OPJ_SIZE_T)-1; /* End of file! */
	if (len > p_nb_bytes)
		len = p_nb_bytes;
	memcpy(p_buffer, sb->data + sb->pos, len);
	sb->pos += len;
	return len;
}

static OPJ_OFF_T fz_opj_stream_skip(OPJ_OFF_T skip, void * p_user_data)
{
	stream_block *sb = (stream_block *)p_user_data;

	if (skip > (OPJ_OFF_T)(sb->size - sb->pos))
		skip = (OPJ_OFF_T)(sb->size - sb->pos);
	sb->pos += skip;
	return sb->pos;
}

static OPJ_BOOL fz_opj_stream_seek(OPJ_OFF_T seek_pos, void * p_user_data)
{
	stream_block *sb = (stream_block *)p_user_data;

	if (seek_pos > (OPJ_OFF_T)sb->size)
		return OPJ_FALSE;
	sb->pos = seek_pos;
	return OPJ_TRUE;
}

static int32_t
safe_mul32(fz_context *ctx, int32_t a, int32_t b)
{
	int64_t res = ((int64_t)a) * b;
	int32_t res32 = (int32_t)res;

	if ((res32) != res)
		fz_throw(ctx, FZ_ERROR_LIMIT, "Overflow while decoding jpx");
	return res32;
}

static int32_t
safe_mla32(fz_context *ctx, int32_t a, int32_t b, int32_t c)
{
	int64_t res = ((int64_t)a) * b + c;
	int32_t res32 = (int32_t)res;

	if ((res32) != res)
		fz_throw(ctx, FZ_ERROR_LIMIT, "Overflow while decoding jpx");
	return res32;
}

static inline void
template_copy_comp(unsigned char *dst0, int w, int h, int stride, const OPJ_INT32 *src, int32_t ox, int32_t oy, OPJ_UINT32 cdx, OPJ_UINT32 cdy, OPJ_UINT32 cw, OPJ_UINT32 ch, OPJ_UINT32 sgnd, OPJ_UINT32 prec, int comps)
{
	int x, y;

	for (y = ch; oy + cdy <= 0 && y > 0; y--)
	{
		oy += cdy;
		dst0 += cdy * stride;
		src += cw;
	}
	for (; y > 0; y--)
	{
		int32_t dymin = oy;
		int32_t dywid = cdy;
		unsigned char *dst1 = dst0 + ox * comps;
		int32_t oox = ox;
		const OPJ_INT32 *src0 = src;

		if (dymin < 0)
			dywid += dymin, dst1 -= dymin * stride, dymin = 0;
		if (dymin >= h)
			break;
		if (dymin + dywid > h)
			dywid = h - dymin;

		for (x = cw; oox + cdx <= 0 && x > 0; x--)
		{
			oox += cdx;
			dst1 += cdx * comps;
			src0++;
		}
		for (; x > 0; x--)
		{
			OPJ_INT32 v;
			int32_t xx, yy;
			int32_t dxmin = oox;
			int32_t dxwid = cdx;
			unsigned char *dst2;

			v = *src0++;

			if (sgnd)
				v = v + (1 << (prec - 1));
			if (prec > 8)
				v = v >> (prec - 8);
			else if (prec < 8)
				v = v << (8 - prec);

			if (dxmin < 0)
				dxwid += dxmin, dst1 -= dxmin * comps, dxmin = 0;
			if (dxmin >= w)
				break;
			if (dxmin + dxwid > w)
				dxwid = w - dxmin;

			dst2 = dst1;
			for (yy = dywid; yy > 0; yy--)
			{
				unsigned char *dst3 = dst2;
				for (xx = dxwid; xx > 0; xx--)
				{
					*dst3 = v;
					dst3 += comps;
				}
				dst2 += stride;
			}
			dst1 += comps * cdx;
			oox += cdx;
		}
		dst0 += stride * cdy;
		src += cw;
		oy += cdy;
	}
}

static void
copy_jpx_to_pixmap(fz_context *ctx, fz_pixmap *img, opj_image_t *jpx)
{
	unsigned char *dst;
	int stride, comps;
	int w = img->w;
	int h = img->h;
	int k;

	stride = fz_pixmap_stride(ctx, img);
	comps = fz_pixmap_components(ctx, img);
	dst = fz_pixmap_samples(ctx, img);

	for (k = 0; k < comps; k++)
	{
		opj_image_comp_t *comp = &(jpx->comps[k]);
		OPJ_UINT32 cdx = comp->dx;
		OPJ_UINT32 cdy = comp->dy;
		OPJ_UINT32 cw = comp->w;
		OPJ_UINT32 ch = comp->h;
		int32_t oy = safe_mul32(ctx, comp->y0, cdy) - jpx->y0;
		int32_t ox = safe_mul32(ctx, comp->x0, cdx) - jpx->x0;
		unsigned char *dst0 = dst + oy * stride;
		int prec = comp->prec;
		int sgnd = comp->sgnd;

		if (comp->data == NULL)
			fz_throw(ctx, FZ_ERROR_FORMAT, "No data for JP2 image component %d", k);

		if (fz_colorspace_is_indexed(ctx, img->colorspace))
		{
			prec = 8; /* Don't do any scaling! */
			sgnd = 0;
		}

		/* Check that none of the following will overflow. */
		(void)safe_mla32(ctx, ch, cdy, oy);
		(void)safe_mla32(ctx, cw, cdx, ox);

		if (cdx == 1 && cdy == 1)
			template_copy_comp(dst0, w, h, stride, comp->data, ox, oy, 1 /*cdx*/, 1 /*cdy*/, cw, ch, sgnd, prec, comps);
		else
			template_copy_comp(dst0, w, h, stride, comp->data, ox, oy, cdx, cdy, cw, ch, sgnd, prec, comps);
		dst++;
	}
}

/* Decode one JPX/JP2 stream.
 *
 * factor > 0 asks openjpeg to stop after discarding that many resolution
 * levels (factor 1 == half size in each dimension, factor 2 == quarter).
 * This is the standard way to make a large JPEG2000 image fit in a small
 * amount of memory: the whole image is still decoded, just at a lower
 * resolution, and the draw code scales the resulting pixmap up.
 *
 * Returns JPX_DECODE_OK and stores the image in *out on success, otherwise
 * returns the stage that failed.
 */
enum
{
	JPX_DECODE_OK = 0,
	JPX_DECODE_HEADER_FAIL = 1,
	JPX_DECODE_IMAGE_FAIL = 2
};

static int
jpx_decode_stream(fz_context *ctx, const unsigned char *data, size_t size,
	fz_colorspace *defcs, int req_w, int req_h, int factor, int onlymeta,
	opj_image_t **out, int *chosen_factor)
{
	opj_dparameters_t params;
	opj_codec_t *codec = NULL;
	opj_image_t *jpx = NULL;
	opj_stream_t *stream = NULL;
	OPJ_CODEC_FORMAT format;
	stream_block sb;
	int ret = JPX_DECODE_IMAGE_FAIL;

	*out = NULL;
	if (chosen_factor)
		*chosen_factor = factor;

#ifdef FZ_JPX_TIMING
#ifdef _WIN32
	DWORD timingStart = GetTickCount();
#else
	clock_t timingStart = clock();
#endif
#endif

	/* Check for SOC marker -- if found we have a bare J2K stream */
	if (data[0] == 0xFF && data[1] == 0x4F)
		format = OPJ_CODEC_J2K;
	else
		format = OPJ_CODEC_JP2;

	opj_set_default_decoder_parameters(&params);
	if (fz_colorspace_is_indexed(ctx, defcs))
		params.flags |= OPJ_DPARAMETERS_IGNORE_PCLR_CMAP_CDEF_FLAG;

	codec = opj_create_decompress(format);
	if (!codec)
		return JPX_DECODE_IMAGE_FAIL;

	opj_set_info_handler(codec, fz_opj_info_callback, ctx);
	opj_set_warning_handler(codec, fz_opj_warning_callback, ctx);
	opj_set_error_handler(codec, fz_opj_error_callback, ctx);
	if (!opj_setup_decoder(codec, &params))
		goto done;

	stream = opj_stream_default_create(OPJ_TRUE);
	if (!stream)
		goto done;
	sb.data = data;
	sb.pos = 0;
	sb.size = size;

	opj_stream_set_read_function(stream, fz_opj_stream_read);
	opj_stream_set_skip_function(stream, fz_opj_stream_skip);
	opj_stream_set_seek_function(stream, fz_opj_stream_seek);
	opj_stream_set_user_data(stream, &sb, NULL);
	/* Set the length to avoid an assert */
	opj_stream_set_user_data_length(stream, size);

#ifdef FZ_JPX_TIMING
	double _t = JPX_NOW_MS();
#endif
	if (!opj_read_header(stream, codec, &jpx))
	{
		ret = JPX_DECODE_HEADER_FAIL;
		goto done;
	}
#ifdef FZ_JPX_TIMING
	fz_warn(ctx, "jpx opj read_header ms=%u", (unsigned)(JPX_NOW_MS() - _t));
#endif

	/* Pick the least downscaling that (a) is enough for the requested tile
	 * size and (b) fits the component-buffer memory budget. full=0, half=1,
	 * quarter=2. A forced factor (FZ_JPX_TEST_FORCE_REDUCE) is a floor. */
	{
		int numcomps = jpx ? jpx->numcomps : 0;
		int iw = (jpx && numcomps > 0) ? jpx->comps[0].w : 0;
		int ih = (jpx && numcomps > 0) ? jpx->comps[0].h : 0;
		size_t required_full =
			((size_t)numcomps * (size_t)iw * (size_t)ih * 4u);
		size_t required = required_full;
		int factor_req = 0;
		int factor_budget = 0;
#ifdef FZ_JPX_AUTO
		if (req_w > 0 && req_h > 0 && numcomps > 0 && iw > 0 && ih > 0)
		{
			/* A/B variant: pick the coarsest level whose decoded size still
			 * covers the display request. */
			double ratio = (double)iw / (double)req_w;
			double ratio_y = (double)ih / (double)req_h;
			if (ratio_y < ratio)
				ratio = ratio_y;
			factor_req = (ratio >= 1.0) ? (int)floor(log2(ratio)) : 0;
			if (factor_req > 4)
				factor_req = 4;
			fz_warn(ctx, "jpx pick full=%dx%d disp=%dx%d ratio=%.2f factor=%d",
				iw, ih, req_w, req_h, ratio, factor_req);
		}
#else
		if (req_w > 0 && req_h > 0 && numcomps > 0 && iw > 0 && ih > 0)
		{
			/* Only reduce when the reduced size still covers the
			 * requested size in both dimensions; never decode below the
			 * display resolution (the reduced decode is scaled back up to
			 * the full image size, so decoding finer than that is free of
			 * extra cost only when the full decode fits the budget). */
			while (factor_req < 2 &&
#ifdef FZ_JPX_L2_UPSCALE
				(iw >> (factor_req + 1)) * 2 >= req_w &&
				(ih >> (factor_req + 1)) * 2 >= req_h)
#else
				(iw >> (factor_req + 1)) >= req_w &&
				(ih >> (factor_req + 1)) >= req_h)
#endif
				++factor_req;
		}
#endif
		while (factor_budget < 2 && required > (size_t)FZ_JPX_MEM_BUDGET)
		{
			++factor_budget;
			required /= 4;
		}
		if (factor < factor_req) factor = factor_req;
		if (factor < factor_budget) factor = factor_budget;
		if (factor > 2) factor = 2;
#ifdef FZ_JPX_FORCE_L2
		factor = FZ_JPX_FORCE_L2;
#endif
#if defined(FZ_JPX_L2_MAX) && !defined(FZ_JPX_AUTO)
		if (factor < FZ_JPX_L2_MAX)
			factor = FZ_JPX_L2_MAX;
#endif
		if (chosen_factor)
			*chosen_factor = factor;
		size_t required_chosen =
			((size_t)numcomps * (size_t)(iw >> factor) *
			 (size_t)(ih >> factor) * 4u);
#ifdef FZ_JPX_TIMING
		fz_warn(ctx, "jpx size full=%dx%d requested=%dx%d factor=%d "
			"required=%u full_required=%u budget=%u",
			iw, ih, req_w, req_h, factor, (unsigned)required_chosen,
			(unsigned)required_full, (unsigned)FZ_JPX_MEM_BUDGET);
#endif
	}

	if (factor > 0)
	{
		if (!opj_set_decoded_resolution_factor(codec, (OPJ_UINT32)factor))
			goto done;
	}

#ifdef FZ_JPX_TIMING
	_t = JPX_NOW_MS();
#endif
	if (!onlymeta && !opj_decode(codec, stream, jpx))
		goto done;
#ifdef FZ_JPX_TIMING
	fz_warn(ctx, "jpx opj decode ms=%u", (unsigned)(JPX_NOW_MS() - _t));
#endif

	*out = jpx;
	jpx = NULL;
	ret = JPX_DECODE_OK;

done:
	;
#ifdef FZ_JPX_TIMING
#ifdef _WIN32
	unsigned timingMs = (unsigned)(GetTickCount() - timingStart);
#else
	unsigned timingMs =
		(unsigned)((clock() - timingStart) * 1000 / CLOCKS_PER_SEC);
#endif
	/* CE の fz_vsnprintf は %lu を正しく扱わないことがあるため、
	 * 32bit の差分を %u で出す（診断専用）。 */
	fz_warn(ctx, "jpx timing factor=%d ok=%d ms=%u", factor,
		ret == JPX_DECODE_OK ? 1 : 0, timingMs);
	{
		extern unsigned fz_cmyk_lut_hits, fz_cmyk_icc_hits;
		fz_warn(ctx, "image convert via lut=%u lcms=%u", fz_cmyk_lut_hits, fz_cmyk_icc_hits);
	}
#endif
	if (jpx)
		opj_image_destroy(jpx);
	if (stream)
		opj_stream_destroy(stream);
	opj_destroy_codec(codec);
	return ret;
}

/* Optional test hook: force decoding at a reduced resolution to exercise the
 * memory-constrained code path on a machine that has plenty of memory. */
#ifndef FZ_JPX_TEST_FORCE_REDUCE
#define FZ_JPX_TEST_FORCE_REDUCE 0
#endif

/* Fast upscale for a reduced resolution JPX decode.  The caller expects a
 * pixmap of the full image size (image.c keys the tile geometry on
 * image->w/h), but the extra detail a full decode would give is not there.
 * Nearest neighbour replication is memory bandwidth bound and much cheaper
 * than the general filter in fz_scale_pixmap on ARMv4T.
 * Define FZ_JPX_BILINEAR_UPSCALE to use fz_scale_pixmap instead. */
static fz_pixmap *
jpx_upscale_fast(fz_context *ctx, fz_pixmap *src, int w, int h)
{
#ifdef FZ_JPX_BILINEAR_UPSCALE
	return fz_scale_pixmap(ctx, src, src->x, src->y, w, h, NULL);
#else
	fz_pixmap *dst = fz_new_pixmap(ctx, src->colorspace, w, h, src->seps, src->alpha);
	int x, y, n = src->n;
	unsigned char *dp = dst->samples;

	dst->x = src->x;
	dst->y = src->y;
	for (y = 0; y < h; y++)
	{
		const unsigned char *sp = src->samples + (size_t)((int)((int64_t)y * src->h / h)) * src->stride;
		for (x = 0; x < w; x++)
		{
			const unsigned char *sx = sp + (size_t)((int)((int64_t)x * src->w / w)) * n;
			unsigned char *dx = dp + (size_t)x * n;
			int k;
			for (k = 0; k < n; k++)
				dx[k] = sx[k];
		}
		dp += dst->stride;
	}
	if (src->flags & FZ_PIXMAP_FLAG_INTERPOLATE)
		dst->flags |= FZ_PIXMAP_FLAG_INTERPOLATE;
	return dst;
#endif
}

static fz_pixmap *
jpx_read_image(fz_context *ctx, fz_jpxd *state, const unsigned char *data, size_t size,
	fz_colorspace *defcs, int req_w, int req_h, int onlymeta, int *factor_out)
{
	fz_pixmap *img = NULL;
	opj_image_t *jpx = NULL;
	int a, n, k, numcomps;
	int factor, factor_used = 0;
	int used_factor = 0;
	int rc;
	int w, h;
	int dec_w, dec_h;

	fz_var(img);

	if (size < 2)
		fz_throw(ctx, FZ_ERROR_FORMAT, "not enough data to determine image format");

	factor = FZ_JPX_TEST_FORCE_REDUCE;
	if (factor_out)
		*factor_out = 0;
	rc = jpx_decode_stream(ctx, data, size, defcs, req_w, req_h, factor, onlymeta,
		&jpx, &used_factor);
	factor_used = used_factor;

	/* If a full resolution decode fails (typically because openjpeg cannot
	 * allocate the int32 component buffers, e.g. on a 32/64 MB WinCE
	 * device), retry with fewer resolution levels. The image is then
	 * decoded at 1/2 or 1/4 scale, which needs 4x/16x less memory, and
	 * MuPDF scales the pixmap up when drawing. */
#ifndef FZ_JPX_DISABLE_FALLBACK
	if (rc == JPX_DECODE_IMAGE_FAIL && !onlymeta)
	{
		fz_warn(ctx, "JPX decode failed at full resolution; retrying at reduced resolution");
		for (factor = 1; factor <= 2; ++factor)
		{
			rc = jpx_decode_stream(ctx, data, size, defcs, req_w, req_h, factor,
				onlymeta, &jpx, &used_factor);
			factor_used = used_factor;
			if (rc != JPX_DECODE_IMAGE_FAIL)
				break;
		}
	}
#endif

	if (rc == JPX_DECODE_HEADER_FAIL)
		fz_throw(ctx, FZ_ERROR_LIBRARY, "Failed to read JPX header");
	if (rc != JPX_DECODE_OK)
		fz_throw(ctx, FZ_ERROR_LIBRARY, "Failed to decode JPX image");

#if defined(FZ_JPX_TIMING) && defined(FZ_OPJ_DWT_TIMING)
	{
		extern double fz_opj_t1_ms, fz_opj_mct_ms;
		extern unsigned long fz_opj_t1_calls, fz_opj_mct_calls;
		extern double fz_opj_dwt_ms;
		extern unsigned long fz_opj_dwt_calls;
		fz_warn(ctx, "jpx dwt calls=%u us=%u",
			(unsigned)fz_opj_dwt_calls, (unsigned)(fz_opj_dwt_ms * 1000.0 + 0.5));
		{
			extern double fz_opj_tcd_ms;
			extern unsigned long fz_opj_tcd_tiles;
			fz_warn(ctx, "jpx tcd tiles=%u us=%u", (unsigned)fz_opj_tcd_tiles,
				(unsigned)(fz_opj_tcd_ms * 1000.0 + 0.5));
			fz_opj_tcd_ms = 0.0; fz_opj_tcd_tiles = 0;
		}
		fz_warn(ctx, "jpx t1 calls=%u us=%u mct calls=%u us=%u",
			(unsigned)fz_opj_t1_calls, (unsigned)(fz_opj_t1_ms * 1000.0 + 0.5),
			(unsigned)fz_opj_mct_calls, (unsigned)(fz_opj_mct_ms * 1000.0 + 0.5));
		{
			extern double fz_opj_t2_ms, fz_opj_dc_ms, fz_opj_dwt_conv_ms;
			extern unsigned long fz_opj_t2_calls, fz_opj_dc_calls;
			extern unsigned long fz_opj_dwt_conv_calls;
			fz_warn(ctx, "jpx t2 calls=%u us=%u dc calls=%u us=%u",
				(unsigned)fz_opj_t2_calls, (unsigned)(fz_opj_t2_ms * 1000.0 + 0.5),
				(unsigned)fz_opj_dc_calls, (unsigned)(fz_opj_dc_ms * 1000.0 + 0.5));
			fz_warn(ctx, "jpx dwtconv calls=%u us=%u",
				(unsigned)fz_opj_dwt_conv_calls,
				(unsigned)(fz_opj_dwt_conv_ms * 1000.0 + 0.5));
			{
				extern double fz_opj_j2kinit_ms;
				extern unsigned long fz_opj_j2kinit_calls;
				fz_warn(ctx, "jpx j2kinit calls=%u us=%u",
					(unsigned)fz_opj_j2kinit_calls,
					(unsigned)(fz_opj_j2kinit_ms * 1000.0 + 0.5));
				fz_opj_j2kinit_ms = 0.0; fz_opj_j2kinit_calls = 0;
			}
			fz_opj_t2_ms = 0.0; fz_opj_t2_calls = 0;
			fz_opj_dc_ms = 0.0; fz_opj_dc_calls = 0;
			fz_opj_dwt_conv_ms = 0.0; fz_opj_dwt_conv_calls = 0;
		}
		fz_opj_t1_ms = 0.0; fz_opj_t1_calls = 0;
		fz_opj_mct_ms = 0.0; fz_opj_mct_calls = 0;
		fz_opj_dwt_ms = 0.0;
		fz_opj_dwt_calls = 0;
	}
#endif

	/* Keep factor_used as reported by jpx_decode_stream(): the requested
	 * factor is only a floor, the budget may have forced a coarser decode.
	 * (0002 used to overwrite it with the requested value here, which made
	 * the caller believe no subsampling had happened.) */

	/* jpx should never be NULL here, but check anyway */
	if (!jpx)
		fz_throw(ctx, FZ_ERROR_LIBRARY, "opj_decode failed");

	numcomps = (int)jpx->numcomps;

	/* Count number of alpha and color channels */
	switch (jpx->color_space)
	{
	default:
	case OPJ_CLRSPC_UNKNOWN:
	case OPJ_CLRSPC_UNSPECIFIED:
		if (defcs && defcs->n <= numcomps)
		{
			n = defcs->n;
		}
		else
		{
			if (numcomps >= 3)
			{
				fz_warn(ctx, "unknown JPX colorspace; assuming RGB");
				n = 3;
			}
			else
			{
				fz_warn(ctx, "unknown JPX colorspace; assuming Gray");
				n = 1;
			}
		}
		break;
	case OPJ_CLRSPC_SRGB:
	case OPJ_CLRSPC_SYCC:
	case OPJ_CLRSPC_EYCC:
		n = 3;
		break;
	case OPJ_CLRSPC_GRAY:
		n = 1;
		break;
	case OPJ_CLRSPC_CMYK:
		n = 4;
		break;

	}

	if (n > numcomps)
	{
		fz_warn(ctx, "JPX numcomps (%d) doesn't match color_space (%d)", numcomps, n);
		n = numcomps;
	}
	a = numcomps - n;

	if (!onlymeta)
	{
		for (k = 0; k < numcomps; ++k)
		{
			if (!jpx->comps[k].data)
			{
				opj_image_destroy(jpx);
				fz_throw(ctx, FZ_ERROR_FORMAT, "image components are missing data");
			}
		}
	}

	w = state->width = jpx->x1 - jpx->x0;
	h = state->height = jpx->y1 - jpx->y0;
	dec_w = w;
	dec_h = h;
	if (numcomps > 0 && jpx->comps[0].w > 0 && jpx->comps[0].h > 0 &&
		((int)jpx->comps[0].w != w || (int)jpx->comps[0].h != h))
	{
		/* A reduced resolution decode leaves image->x0/x1 at the full
		 * size but returns smaller components.  The pixmap handed back to
		 * MuPDF must still have the *full* image dimensions (image.c keys
		 * the tile geometry on image->w/h); decode into the small pixmap
		 * and scale it up below. */
		dec_w = (int)jpx->comps[0].w;
		dec_h = (int)jpx->comps[0].h;
	}
	state->xres = 72; /* openjpeg does not read the JPEG 2000 resc box */
	state->yres = 72; /* openjpeg does not read the JPEG 2000 resc box */

	if (w < 0 || h < 0)
	{
		opj_image_destroy(jpx);
		fz_throw(ctx, FZ_ERROR_LIMIT, "Unbelievable size for jpx");
	}

	state->cs = NULL;

	if (defcs)
	{
		if (defcs->n == n)
			state->cs = fz_keep_colorspace(ctx, defcs);
		else
			fz_warn(ctx, "jpx file and dict colorspace do not match");
	}

#if FZ_ENABLE_ICC
	if (!state->cs && jpx->icc_profile_buf && jpx->icc_profile_len > 0)
	{
		fz_buffer *cbuf = NULL;
		fz_var(cbuf);

		fz_try(ctx)
		{
			cbuf = fz_new_buffer_from_copied_data(ctx, jpx->icc_profile_buf, jpx->icc_profile_len);
			state->cs = fz_new_icc_colorspace(ctx, FZ_COLORSPACE_NONE, 0, NULL, cbuf);
		}
		fz_always(ctx)
			fz_drop_buffer(ctx, cbuf);
		fz_catch(ctx)
		{
			fz_rethrow_if(ctx, FZ_ERROR_SYSTEM);
			fz_report_error(ctx);
			fz_warn(ctx, "ignoring embedded ICC profile in JPX");
		}

		if (state->cs && state->cs->n != n)
		{
			fz_warn(ctx, "invalid number of components in ICC profile, ignoring ICC profile in JPX");
			fz_drop_colorspace(ctx, state->cs);
			state->cs = NULL;
		}
	}
#endif

	if (!state->cs)
	{
		switch (n)
		{
		case 1: state->cs = fz_keep_colorspace(ctx, fz_device_gray(ctx)); break;
		case 3: state->cs = fz_keep_colorspace(ctx, fz_device_rgb(ctx)); break;
		case 4: state->cs = fz_keep_colorspace(ctx, fz_device_cmyk(ctx)); break;
		default:
			{
				opj_image_destroy(jpx);
				fz_throw(ctx, FZ_ERROR_FORMAT, "unsupported number of components: %d", n);
			}
		}
	}

	if (onlymeta)
	{
		opj_image_destroy(jpx);
		return NULL;
	}

	fz_try(ctx)
	{
		a = !!a; /* ignore any superfluous alpha channels */
#ifdef FZ_JPX_TIMING
		{
			double _t = JPX_NOW_MS();
			img = fz_new_pixmap(ctx, state->cs, dec_w, dec_h, NULL, a);
			fz_warn(ctx, "jpx pixmap alloc %dx%d n=%d ms=%u", dec_w, dec_h, img->n,
				(unsigned)(JPX_NOW_MS() - _t));
			_t = JPX_NOW_MS();
			fz_clear_pixmap_with_value(ctx, img, 0);
			fz_warn(ctx, "jpx clear ms=%u", (unsigned)(JPX_NOW_MS() - _t));
			_t = JPX_NOW_MS();
#ifdef FZ_JPX_SKIP_COPY
			/* experiment: skip the int32 -> byte copy */
#else
			copy_jpx_to_pixmap(ctx, img, jpx);
#endif
			fz_warn(ctx, "jpx copy ms=%u", (unsigned)(JPX_NOW_MS() - _t));
		}
#else
		img = fz_new_pixmap(ctx, state->cs, dec_w, dec_h, NULL, a);
		fz_clear_pixmap_with_value(ctx, img, 0);
		copy_jpx_to_pixmap(ctx, img, jpx);
#endif

#ifdef FZ_JPX_TIMING
		{
			double _t = JPX_NOW_MS();
			if (jpx->color_space == OPJ_CLRSPC_SYCC && n == 3 && a == 0)
				jpx_ycc_to_rgb(ctx, img, 1, 1);
			if (a)
				fz_premultiply_pixmap(ctx, img);
			fz_warn(ctx, "jpx ycc/premul ms=%u", (unsigned)(JPX_NOW_MS() - _t));
		}
#else
		if (jpx->color_space == OPJ_CLRSPC_SYCC && n == 3 && a == 0)
			jpx_ycc_to_rgb(ctx, img, 1, 1);
		if (a)
			fz_premultiply_pixmap(ctx, img);
#endif

#ifdef FZ_JPX_SCALE_UP
		if (dec_w != w || dec_h != h)
		{
#ifdef FZ_JPX_TIMING
			clock_t upStart = clock();
#endif
			fz_pixmap *up = jpx_upscale_fast(ctx, img, w, h);
			if (!up)
				fz_throw(ctx, FZ_ERROR_LIMIT, "cannot upscale reduced JPX decode");
			fz_drop_pixmap(ctx, img);
			img = up;
#ifdef FZ_JPX_TIMING
			fz_warn(ctx, "jpx upscale %dx%d -> %dx%d ms=%u", dec_w, dec_h,
				w, h, (unsigned)((clock() - upStart) * 1000 / CLOCKS_PER_SEC));
#endif
		}
#endif
	}
	fz_always(ctx)
	{
		fz_drop_colorspace(ctx, state->cs);
		opj_image_destroy(jpx);
	}
	fz_catch(ctx)
	{
		fz_drop_pixmap(ctx, img);
		fz_rethrow(ctx);
	}

	if (factor_out)
		*factor_out = factor_used;
	return img;
}

fz_pixmap *
fz_load_jpx_w2(fz_context *ctx, const unsigned char *data, size_t size,
	int w, int h, fz_colorspace *defcs, int *factor_used)
{
	fz_jpxd state = { 0 };
	fz_pixmap *pix = NULL;

	fz_try(ctx)
	{
		fz_opj_lock(ctx);
		pix = jpx_read_image(ctx, &state, data, size, defcs, w, h, 0, factor_used);
	}
	fz_always(ctx)
		fz_opj_unlock(ctx);
	fz_catch(ctx)
		fz_rethrow(ctx);

	return pix;
}

fz_pixmap *
fz_load_jpx_w(fz_context *ctx, const unsigned char *data, size_t size,
	int w, int h, fz_colorspace *defcs)
{
	fz_jpxd state = { 0 };
	fz_pixmap *pix = NULL;

#ifdef FZ_JPX_NO_DRAW
	/* Diagnostic only: skip JPX decoding/drawing and return a 1x1 tile.
	 * This measures the page's non-image drawing cost. */
	(void)data; (void)size; (void)w; (void)h;
	pix = fz_new_pixmap(ctx, defcs ? defcs : fz_device_rgb(ctx), 1, 1, NULL, 0);
	fz_clear_pixmap_with_value(ctx, pix, 255);
	return pix;
#endif

	fz_try(ctx)
	{
		fz_opj_lock(ctx);
		pix = jpx_read_image(ctx, &state, data, size, defcs, w, h, 0, NULL);
	}
	fz_always(ctx)
		fz_opj_unlock(ctx);
	fz_catch(ctx)
		fz_rethrow(ctx);

	return pix;
}

fz_pixmap *
fz_load_jpx(fz_context *ctx, const unsigned char *data, size_t size, fz_colorspace *defcs)
{
	return fz_load_jpx_w(ctx, data, size, 0, 0, defcs);
}

void
fz_load_jpx_info(fz_context *ctx, const unsigned char *data, size_t size, int *wp, int *hp, int *xresp, int *yresp, fz_colorspace **cspacep, fz_colorspace *defcs)
{
	fz_jpxd state = { 0 };

	fz_try(ctx)
	{
		fz_opj_lock(ctx);
		jpx_read_image(ctx, &state, data, size, defcs, 0, 0, 1, NULL);
	}
	fz_always(ctx)
		fz_opj_unlock(ctx);
	fz_catch(ctx)
		fz_rethrow(ctx);

	*cspacep = state.cs;
	*wp = state.width;
	*hp = state.height;
	*xresp = state.xres;
	*yresp = state.yres;
}

#else /* FZ_ENABLE_JPX */

fz_pixmap *
fz_load_jpx_w(fz_context *ctx, const unsigned char *data, size_t size,
	int w, int h, fz_colorspace *defcs)
{
	(void)data; (void)size; (void)w; (void)h; (void)defcs;
	fz_throw(ctx, FZ_ERROR_UNSUPPORTED, "JPX support disabled");
}

fz_pixmap *
fz_load_jpx(fz_context *ctx, const unsigned char *data, size_t size, fz_colorspace *defcs)
{
	return fz_load_jpx_w(ctx, data, size, 0, 0, defcs);
}

void
fz_load_jpx_info(fz_context *ctx, const unsigned char *data, size_t size, int *wp, int *hp, int *xresp, int *yresp, fz_colorspace **cspacep)
{
	fz_throw(ctx, FZ_ERROR_UNSUPPORTED, "JPX support disabled");
}

#endif
