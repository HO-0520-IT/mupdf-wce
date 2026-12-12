/*
 * jpxdec -- minimal standalone JPEG 2000 decoder used by
 * build-scripts/verify-openjpeg-linux.sh.
 *
 * It links the same openjpeg sources and the same generated
 * opj_config_private.h that the Windows CE library build uses, so a Linux
 * run proves that the configuration itself is sane before cross-compiling.
 *
 * Build: see verify-openjpeg-linux.sh (compiled with
 *        -DDONT_OPJ_RENAME_SYMBOLS so the plain opj_* API is used).
 *
 * usage: jpxdec file.jp2 [reduce]
 *        reduce > 0 discards that many resolution levels (1 = half size).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openjpeg.h"

static void on_error(const char *msg, void *data)
{
	(void)data;
	fprintf(stderr, "openjpeg error: %s", msg);
}

static void on_warning(const char *msg, void *data)
{
	(void)data;
	fprintf(stderr, "openjpeg warning: %s", msg);
}

static OPJ_SIZE_T stream_read(void *buf, OPJ_SIZE_T n, void *user)
{
	return fread(buf, 1, n, (FILE *)user);
}

static OPJ_OFF_T stream_skip(OPJ_OFF_T n, void *user)
{
	if (fseek((FILE *)user, (long)n, SEEK_CUR) != 0)
		return (OPJ_OFF_T)-1;
	return n;
}

static OPJ_BOOL stream_seek(OPJ_OFF_T pos, void *user)
{
	return fseek((FILE *)user, (long)pos, SEEK_SET) == 0;
}

int main(int argc, char **argv)
{
	FILE *f;
	long size;
	unsigned char sig[12] = { 0 };
	int reduce = 0;
	opj_dparameters_t params;
	opj_codec_t *codec;
	opj_image_t *image = NULL;
	opj_stream_t *stream;
	OPJ_CODEC_FORMAT format;
	OPJ_UINT32 k;

	if (argc < 2)
	{
		fprintf(stderr, "usage: %s file.jp2 [reduce]\n", argv[0]);
		return 2;
	}
	if (argc > 2)
		reduce = atoi(argv[2]);
	if (reduce < 0)
		reduce = 0;

	f = fopen(argv[1], "rb");
	if (!f)
	{
		perror(argv[1]);
		return 2;
	}
	if (fread(sig, 1, sizeof(sig), f) == 0)
		memset(sig, 0, sizeof(sig));
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size < 2)
	{
		fprintf(stderr, "%s: too small\n", argv[1]);
		return 2;
	}

	/* Bare J2K codestream starts with SOC (0xFF4F), otherwise JP2 boxes. */
	format = (sig[0] == 0xFF && sig[1] == 0x4F) ? OPJ_CODEC_J2K : OPJ_CODEC_JP2;

	opj_set_default_decoder_parameters(&params);
	codec = opj_create_decompress(format);
	if (!codec)
	{
		fprintf(stderr, "opj_create_decompress failed\n");
		return 3;
	}
	opj_set_error_handler(codec, on_error, NULL);
	opj_set_warning_handler(codec, on_warning, NULL);
	if (!opj_setup_decoder(codec, &params))
	{
		fprintf(stderr, "opj_setup_decoder failed\n");
		return 3;
	}

	stream = opj_stream_default_create(OPJ_TRUE);
	opj_stream_set_read_function(stream, stream_read);
	opj_stream_set_skip_function(stream, stream_skip);
	opj_stream_set_seek_function(stream, stream_seek);
	opj_stream_set_user_data(stream, f, NULL);
	opj_stream_set_user_data_length(stream, (OPJ_UINT64)size);

	if (!opj_read_header(stream, codec, &image))
	{
		fprintf(stderr, "opj_read_header failed\n");
		return 3;
	}
	printf("header: %ux%u comps=%u\n",
		(unsigned)(image->x1 - image->x0), (unsigned)(image->y1 - image->y0),
		(unsigned)image->numcomps);

	if (reduce > 0)
	{
		if (!opj_set_decoded_resolution_factor(codec, (OPJ_UINT32)reduce))
		{
			fprintf(stderr, "opj_set_decoded_resolution_factor(%d) failed\n", reduce);
			return 3;
		}
		printf("reduced: factor=%d\n", reduce);
	}

	if (!opj_decode(codec, stream, image))
	{
		fprintf(stderr, "opj_decode failed\n");
		return 3;
	}

	if (image->numcomps > 0)
		printf("decoded: %ux%u comps=%u\n",
			(unsigned)image->comps[0].w, (unsigned)image->comps[0].h,
			(unsigned)image->numcomps);
	for (k = 0; k < image->numcomps; ++k)
		printf("  comp%u: w=%u h=%u dx=%u dy=%u prec=%u data=%s\n",
			(unsigned)k, (unsigned)image->comps[k].w, (unsigned)image->comps[k].h,
			(unsigned)image->comps[k].dx, (unsigned)image->comps[k].dy,
			(unsigned)image->comps[k].prec,
			image->comps[k].data ? "ok" : "NULL");

	opj_stream_destroy(stream);
	opj_destroy_codec(codec);
	opj_image_destroy(image);
	fclose(f);

	printf("OK\n");
	return 0;
}
