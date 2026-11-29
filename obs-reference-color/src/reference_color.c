/*
 * Reference Color Match: an OBS Studio video filter.
 *
 * Auto-match
 *   The mean and standard deviation of each CIELAB channel are measured from
 *   the reference photo once (when the file is chosen). For the live frame,
 *   the same statistics are measured every frame from a 64x36 GPU downsample
 *   that is read back one frame later, then smoothed. The shader moves each
 *   pixel's Lab values so the live statistics match the reference statistics
 *   (Reinhard et al., 2001).
 *
 * Fine tuning
 *   Brightness, contrast, highlights, shadows, black/white level, gamma,
 *   saturation, vibrance, temperature and tint are applied after the match.
 *   Every control defaults to a neutral value, so the filter changes nothing
 *   until you move a slider.
 */

#include <obs-module.h>
#include <graphics/vec3.h>
#include <util/bmem.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wchar.h>
#endif

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Matches a filter's colors and tone to a reference photo, with manual fine-tuning controls.";
}

#define PLUGIN_ID "reference_color_filter"
#define PLUGIN_NAME "Reference Color Match"
#define EFFECT_FILE "reference_color.effect"

/* Resolution of the live-frame statistics sample. */
#define STATS_W 64
#define STATS_H 36
/* Longest edge used when measuring the reference photo. */
#define REF_MAX_EDGE 256

struct rc_filter {
	obs_source_t *source;
	gs_effect_t *effect;

	gs_texrender_t *stats_target;
	gs_stagesurf_t *stage;
	bool stage_pending;

	/* Live-frame statistics, smoothed over time. */
	bool has_src_stats;
	float src_mean[3];
	float src_std[3];

	/* Reference statistics, measured when the file changes. */
	bool has_ref_stats;
	char *ref_path;
	float ref_mean[3];
	float ref_std[3];

	/* Settings, already converted to shader units. */
	bool match_enabled;
	float match_strength; /* 0..1 */
	float adapt_speed;    /* 0..1 per frame */
	float brightness;     /* -1..1 */
	float contrast;       /* factor, 1 = neutral */
	float highlights;     /* -1..1 */
	float shadows;        /* -1..1 */
	float black_point;    /* 0..0.3 */
	float white_point;    /* 0.7..1 */
	float gamma_exp;      /* 1 / gamma */
	float saturation;     /* factor, 1 = neutral */
	float vibrance;       /* -1..1 */
	float temperature;    /* -1..1 */
	float tint;           /* -1..1 */

	/* Cached shader parameters. */
	gs_eparam_t *p_src_mean;
	gs_eparam_t *p_src_std;
	gs_eparam_t *p_ref_mean;
	gs_eparam_t *p_ref_std;
	gs_eparam_t *p_match_amount;
	gs_eparam_t *p_brightness;
	gs_eparam_t *p_contrast;
	gs_eparam_t *p_highlights;
	gs_eparam_t *p_shadows;
	gs_eparam_t *p_black_point;
	gs_eparam_t *p_white_point;
	gs_eparam_t *p_gamma_exp;
	gs_eparam_t *p_saturation;
	gs_eparam_t *p_vibrance;
	gs_eparam_t *p_temperature;
	gs_eparam_t *p_tint;
};

/* ------------------------------------------------------------------------- */
/* Color math (must match the shader's rgb_to_lab exactly)                  */
/* ------------------------------------------------------------------------- */

static inline float srgb_to_linear(float c)
{
	return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static inline float lab_f(float t)
{
	return t > 0.008856f ? cbrtf(t) : 7.787f * t + 16.0f / 116.0f;
}

static void rgb8_to_lab(uint8_t r8, uint8_t g8, uint8_t b8, float lab[3])
{
	const float r = srgb_to_linear((float)r8 / 255.0f);
	const float g = srgb_to_linear((float)g8 / 255.0f);
	const float b = srgb_to_linear((float)b8 / 255.0f);

	/* D65 white point. */
	const float X = (0.4124564f * r + 0.3575761f * g + 0.1804375f * b) / 0.95047f;
	const float Y = 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
	const float Z = (0.0193339f * r + 0.1191920f * g + 0.9503041f * b) / 1.08883f;

	const float fx = lab_f(X);
	const float fy = lab_f(Y);
	const float fz = lab_f(Z);

	lab[0] = 116.0f * fy - 16.0f;
	lab[1] = 500.0f * (fx - fy);
	lab[2] = 200.0f * (fy - fz);
}

/* Mean and standard deviation of Lab over an RGBA8 buffer. */
static void compute_lab_stats(const uint8_t *data, uint32_t w, uint32_t h, uint32_t linesize, float mean[3],
			      float stddev[3])
{
	double sum[3] = {0.0, 0.0, 0.0};
	double sq[3] = {0.0, 0.0, 0.0};
	const double n = (double)w * (double)h;

	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *row = data + (size_t)y * linesize;
		for (uint32_t x = 0; x < w; x++) {
			float lab[3];
			rgb8_to_lab(row[x * 4 + 0], row[x * 4 + 1], row[x * 4 + 2], lab);
			for (int c = 0; c < 3; c++) {
				sum[c] += lab[c];
				sq[c] += (double)lab[c] * lab[c];
			}
		}
	}

	for (int c = 0; c < 3; c++) {
		const double m = sum[c] / n;
		double var = sq[c] / n - m * m;
		if (var < 0.0)
			var = 0.0;
		mean[c] = (float)m;
		stddev[c] = (float)sqrt(var);
		if (stddev[c] < 1e-3f)
			stddev[c] = 1e-3f;
	}
}

/* ------------------------------------------------------------------------- */
/* Reference photo                                                           */
/* ------------------------------------------------------------------------- */

/*
 * Decodes the reference photo and returns a downscaled RGBA8 buffer (stride
 * w * 4, alpha 255). Returns NULL on failure. Caller frees with bfree().
 */
#if defined(__APPLE__)

/* macOS: ImageIO decodes JPEG, PNG, HEIC, TIFF, BMP and WebP, and applies color profiles. */
static uint8_t *read_reference_rgba(const char *path, uint32_t *out_w, uint32_t *out_h)
{
	CFStringRef cf_path = CFStringCreateWithCString(kCFAllocatorDefault, path, kCFStringEncodingUTF8);
	if (!cf_path)
		return NULL;

	CFURLRef url = CFURLCreateWithFileSystemPath(kCFAllocatorDefault, cf_path, kCFURLPOSIXPathStyle, false);
	CFRelease(cf_path);
	if (!url)
		return NULL;

	CGImageSourceRef src = CGImageSourceCreateWithURL(url, NULL);
	CFRelease(url);
	if (!src)
		return NULL;

	CGImageRef image = CGImageSourceCreateImageAtIndex(src, 0, NULL);
	CFRelease(src);
	if (!image)
		return NULL;

	const size_t iw = CGImageGetWidth(image);
	const size_t ih = CGImageGetHeight(image);
	if (iw == 0 || ih == 0) {
		CGImageRelease(image);
		return NULL;
	}

	const double scale = fmin(1.0, (double)REF_MAX_EDGE / (double)(iw > ih ? iw : ih));
	const size_t w = (size_t)fmax(1.0, round((double)iw * scale));
	const size_t h = (size_t)fmax(1.0, round((double)ih * scale));

	uint8_t *buf = bzalloc(w * h * 4);
	CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CGContextRef ctx = CGBitmapContextCreate(buf, w, h, 8, w * 4, cs,
						 kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big);
	CGColorSpaceRelease(cs);

	if (ctx) {
		CGRect rect = CGRectMake(0, 0, (CGFloat)w, (CGFloat)h);
		CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 1.0);
		CGContextFillRect(ctx, rect);
		CGContextDrawImage(ctx, rect, image);
		CGContextRelease(ctx);
	} else {
		bfree(buf);
		buf = NULL;
	}

	CGImageRelease(image);
	if (buf) {
		*out_w = (uint32_t)w;
		*out_h = (uint32_t)h;
	}
	return buf;
}

#else

/* Windows and other platforms: stb_image (public domain) decodes JPEG, PNG, BMP, TGA, GIF and PSD.
 * HEIC and WebP are not supported on this path. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "vendor/stb_image.h"

static uint8_t *read_reference_rgba(const char *path, uint32_t *out_w, uint32_t *out_h)
{
#if defined(_WIN32)
	/* Paths arrive as UTF-8; Windows file APIs need UTF-16. */
	const int wlen = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
	if (wlen <= 0)
		return NULL;
	wchar_t *wpath = bmalloc(sizeof(wchar_t) * (size_t)wlen);
	MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wlen);
	FILE *fp = _wfopen(wpath, L"rb");
	bfree(wpath);
#else
	FILE *fp = fopen(path, "rb");
#endif
	if (!fp)
		return NULL;

	fseek(fp, 0, SEEK_END);
	const long size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (size <= 0) {
		fclose(fp);
		return NULL;
	}

	uint8_t *file = bmalloc((size_t)size);
	const size_t got = fread(file, 1, (size_t)size, fp);
	fclose(fp);
	if (got != (size_t)size) {
		bfree(file);
		return NULL;
	}

	int iw = 0, ih = 0, comp = 0;
	uint8_t *img = stbi_load_from_memory(file, (int)size, &iw, &ih, &comp, 3);
	bfree(file);
	if (!img)
		return NULL;
	if (iw <= 0 || ih <= 0) {
		stbi_image_free(img);
		return NULL;
	}

	const double scale = fmin(1.0, (double)REF_MAX_EDGE / (double)(iw > ih ? iw : ih));
	const uint32_t w = (uint32_t)fmax(1.0, round((double)iw * scale));
	const uint32_t h = (uint32_t)fmax(1.0, round((double)ih * scale));

	/* Nearest-neighbour downscale to the working size. */
	uint8_t *buf = bzalloc((size_t)w * h * 4);
	for (uint32_t y = 0; y < h; y++) {
		const int sy = (int)(((double)y + 0.5) * ih / h);
		for (uint32_t x = 0; x < w; x++) {
			const int sx = (int)(((double)x + 0.5) * iw / w);
			const uint8_t *src = img + ((size_t)sy * iw + sx) * 3;
			uint8_t *dst = buf + ((size_t)y * w + x) * 4;
			dst[0] = src[0];
			dst[1] = src[1];
			dst[2] = src[2];
			dst[3] = 255;
		}
	}

	stbi_image_free(img);
	*out_w = w;
	*out_h = h;
	return buf;
}

#endif

static bool load_reference_stats(struct rc_filter *f, const char *path)
{
	if (!path || !*path)
		return false;

	uint32_t w = 0, h = 0;
	uint8_t *buf = read_reference_rgba(path, &w, &h);
	if (!buf)
		return false;

	compute_lab_stats(buf, w, h, w * 4, f->ref_mean, f->ref_std);
	bfree(buf);
	return true;
}

/* ------------------------------------------------------------------------- */
/* Live-frame statistics                                                     */
/* ------------------------------------------------------------------------- */

static void blend_src_stats(struct rc_filter *f, const float mean[3], const float stddev[3])
{
	if (!f->has_src_stats) {
		memcpy(f->src_mean, mean, sizeof(f->src_mean));
		memcpy(f->src_std, stddev, sizeof(f->src_std));
		f->has_src_stats = true;
		return;
	}

	float a = f->adapt_speed;
	if (a < 0.001f)
		a = 0.001f;
	if (a > 1.0f)
		a = 1.0f;

	for (int c = 0; c < 3; c++) {
		f->src_mean[c] += a * (mean[c] - f->src_mean[c]);
		f->src_std[c] += a * (stddev[c] - f->src_std[c]);
	}
}

/*
 * Samples the current input frame. The GPU downsample from the previous frame
 * is read back first, so this never stalls the render thread.
 */
static void sample_live_frame(struct rc_filter *f)
{
	if (f->stage_pending) {
		uint8_t *data = NULL;
		uint32_t linesize = 0;
		if (gs_stagesurface_map(f->stage, &data, &linesize)) {
			float mean[3], stddev[3];
			compute_lab_stats(data, STATS_W, STATS_H, linesize, mean, stddev);
			gs_stagesurface_unmap(f->stage);
			blend_src_stats(f, mean, stddev);
		}
		f->stage_pending = false;
	}

	if (gs_texrender_begin(f->stats_target, STATS_W, STATS_H)) {
		struct vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
		gs_ortho(0.0f, (float)STATS_W, 0.0f, (float)STATS_H, -100.0f, 100.0f);

		obs_source_process_filter_tech_end(f->source, f->effect, STATS_W, STATS_H, "Downsample");
		gs_texrender_end(f->stats_target);

		gs_stage_texture(f->stage, gs_texrender_get_texture(f->stats_target));
		f->stage_pending = true;
	}
}

/* ------------------------------------------------------------------------- */
/* Shader parameter helpers                                                  */
/* ------------------------------------------------------------------------- */

static void set_float(gs_eparam_t *p, float v)
{
	if (p)
		gs_effect_set_float(p, v);
}

static void set_vec3(gs_eparam_t *p, const float v[3])
{
	if (!p)
		return;
	struct vec3 vec;
	vec3_set(&vec, v[0], v[1], v[2]);
	gs_effect_set_vec3(p, &vec);
}

static void cache_params(struct rc_filter *f)
{
	gs_effect_t *e = f->effect;
	f->p_src_mean = gs_effect_get_param_by_name(e, "src_mean");
	f->p_src_std = gs_effect_get_param_by_name(e, "src_std");
	f->p_ref_mean = gs_effect_get_param_by_name(e, "ref_mean");
	f->p_ref_std = gs_effect_get_param_by_name(e, "ref_std");
	f->p_match_amount = gs_effect_get_param_by_name(e, "match_amount");
	f->p_brightness = gs_effect_get_param_by_name(e, "brightness");
	f->p_contrast = gs_effect_get_param_by_name(e, "contrast");
	f->p_highlights = gs_effect_get_param_by_name(e, "highlights");
	f->p_shadows = gs_effect_get_param_by_name(e, "shadows");
	f->p_black_point = gs_effect_get_param_by_name(e, "black_point");
	f->p_white_point = gs_effect_get_param_by_name(e, "white_point");
	f->p_gamma_exp = gs_effect_get_param_by_name(e, "gamma_exp");
	f->p_saturation = gs_effect_get_param_by_name(e, "saturation");
	f->p_vibrance = gs_effect_get_param_by_name(e, "vibrance");
	f->p_temperature = gs_effect_get_param_by_name(e, "temperature");
	f->p_tint = gs_effect_get_param_by_name(e, "tint");
}

/* ------------------------------------------------------------------------- */
/* Settings                                                                  */
/* ------------------------------------------------------------------------- */

static void load_settings(struct rc_filter *f, obs_data_t *s)
{
	f->match_enabled = obs_data_get_bool(s, "match_enabled");
	f->match_strength = (float)obs_data_get_int(s, "match_strength") / 100.0f;
	f->adapt_speed = (float)obs_data_get_int(s, "adapt_speed") / 100.0f;

	f->brightness = (float)obs_data_get_int(s, "brightness") / 100.0f;
	f->contrast = 1.0f + (float)obs_data_get_int(s, "contrast") / 100.0f;
	f->highlights = (float)obs_data_get_int(s, "highlights") / 100.0f;
	f->shadows = (float)obs_data_get_int(s, "shadows") / 100.0f;
	f->black_point = (float)obs_data_get_int(s, "black_level") / 100.0f * 0.3f;
	f->white_point = 1.0f - (float)obs_data_get_int(s, "white_level") / 100.0f * 0.3f;

	double gamma = obs_data_get_double(s, "gamma");
	if (gamma < 0.1)
		gamma = 0.1;
	f->gamma_exp = 1.0f / (float)gamma;

	f->saturation = (float)obs_data_get_int(s, "saturation") / 100.0f;
	f->vibrance = (float)obs_data_get_int(s, "vibrance") / 100.0f;
	f->temperature = (float)obs_data_get_int(s, "temperature") / 100.0f;
	f->tint = (float)obs_data_get_int(s, "tint") / 100.0f;
}

/* ------------------------------------------------------------------------- */
/* Source lifecycle                                                          */
/* ------------------------------------------------------------------------- */

static const char *rc_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return PLUGIN_NAME;
}

static void rc_update(void *data, obs_data_t *settings)
{
	struct rc_filter *f = data;

	load_settings(f, settings);

	const char *path = obs_data_get_string(settings, "reference_path");
	if (!f->ref_path || strcmp(path, f->ref_path) != 0) {
		bfree(f->ref_path);
		f->ref_path = bstrdup(path ? path : "");
		f->has_ref_stats = load_reference_stats(f, f->ref_path);
		if (!f->has_ref_stats && *f->ref_path)
			blog(LOG_WARNING, "[%s] could not read reference image: %s", PLUGIN_ID, f->ref_path);
	}
}

static void *rc_create(obs_data_t *settings, obs_source_t *source)
{
	struct rc_filter *f = bzalloc(sizeof(*f));
	f->source = source;

	char *effect_path = obs_module_file(EFFECT_FILE);
	obs_enter_graphics();
	if (effect_path) {
		f->effect = gs_effect_create_from_file(effect_path, NULL);
	}
	if (f->effect) {
		f->stats_target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		f->stage = gs_stagesurface_create(STATS_W, STATS_H, GS_RGBA);
		cache_params(f);
	} else {
		blog(LOG_ERROR, "[%s] failed to load effect: %s", PLUGIN_ID, effect_path ? effect_path : EFFECT_FILE);
	}
	obs_leave_graphics();
	bfree(effect_path);

	rc_update(f, settings);
	return f;
}

static void rc_destroy(void *data)
{
	struct rc_filter *f = data;

	obs_enter_graphics();
	if (f->stats_target)
		gs_texrender_destroy(f->stats_target);
	if (f->stage)
		gs_stagesurface_destroy(f->stage);
	if (f->effect)
		gs_effect_destroy(f->effect);
	obs_leave_graphics();

	bfree(f->ref_path);
	bfree(f);
}

static void rc_defaults(obs_data_t *s)
{
	obs_data_set_default_bool(s, "match_enabled", true);
	obs_data_set_default_int(s, "match_strength", 100);
	obs_data_set_default_int(s, "adapt_speed", 5);

	obs_data_set_default_int(s, "brightness", 0);
	obs_data_set_default_int(s, "contrast", 0);
	obs_data_set_default_int(s, "highlights", 0);
	obs_data_set_default_int(s, "shadows", 0);
	obs_data_set_default_int(s, "black_level", 0);
	obs_data_set_default_int(s, "white_level", 0);
	obs_data_set_default_double(s, "gamma", 1.0);
	obs_data_set_default_int(s, "saturation", 100);
	obs_data_set_default_int(s, "vibrance", 0);
	obs_data_set_default_int(s, "temperature", 0);
	obs_data_set_default_int(s, "tint", 0);
}

static obs_properties_t *rc_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_path(props, "reference_path", "Reference image", OBS_PATH_FILE,
				"Images (*.jpg *.jpeg *.png *.heic *.heif *.tif *.tiff *.bmp *.webp);;"
				"All files (*.*)",
				NULL);
	obs_properties_add_bool(props, "match_enabled", "Auto-match to reference");
	obs_properties_add_int_slider(props, "match_strength", "Match strength (%)", 0, 100, 1);
	obs_properties_add_int_slider(props, "adapt_speed", "Adaptation speed (%/frame)", 1, 50, 1);

	obs_properties_t *tone = obs_properties_create();
	obs_properties_add_group(props, "fine_tuning", "Fine tuning", OBS_GROUP_NORMAL, tone);
	obs_properties_add_int_slider(tone, "brightness", "Brightness", -100, 100, 1);
	obs_properties_add_int_slider(tone, "contrast", "Contrast", -100, 100, 1);
	obs_properties_add_int_slider(tone, "highlights", "Highlights", -100, 100, 1);
	obs_properties_add_int_slider(tone, "shadows", "Shadows", -100, 100, 1);
	obs_properties_add_int_slider(tone, "black_level", "Black level", 0, 100, 1);
	obs_properties_add_int_slider(tone, "white_level", "White level", 0, 100, 1);
	obs_properties_add_float_slider(tone, "gamma", "Gamma", 0.5, 2.0, 0.01);
	obs_properties_add_int_slider(tone, "saturation", "Saturation (%)", 0, 200, 1);
	obs_properties_add_int_slider(tone, "vibrance", "Vibrance", -100, 100, 1);
	obs_properties_add_int_slider(tone, "temperature", "Temperature (cool / warm)", -100, 100, 1);
	obs_properties_add_int_slider(tone, "tint", "Tint (green / magenta)", -100, 100, 1);

	return props;
}

/* ------------------------------------------------------------------------- */
/* Rendering                                                                 */
/* ------------------------------------------------------------------------- */

static void rc_video_render(void *data, gs_effect_t *unused)
{
	UNUSED_PARAMETER(unused);
	struct rc_filter *f = data;

	if (!f->effect) {
		obs_source_skip_video_filter(f->source);
		return;
	}

	if (!obs_source_process_filter_begin(f->source, GS_RGBA, OBS_NO_DIRECT_RENDERING))
		return;

	const bool want_match = f->match_enabled && f->match_strength > 0.0f && f->has_ref_stats;
	if (want_match)
		sample_live_frame(f);

	const bool apply_match = want_match && f->has_src_stats;

	set_float(f->p_match_amount, apply_match ? f->match_strength : 0.0f);
	set_vec3(f->p_src_mean, f->src_mean);
	set_vec3(f->p_src_std, f->src_std);
	set_vec3(f->p_ref_mean, f->ref_mean);
	set_vec3(f->p_ref_std, f->ref_std);

	set_float(f->p_brightness, f->brightness);
	set_float(f->p_contrast, f->contrast);
	set_float(f->p_highlights, f->highlights);
	set_float(f->p_shadows, f->shadows);
	set_float(f->p_black_point, f->black_point);
	set_float(f->p_white_point, f->white_point);
	set_float(f->p_gamma_exp, f->gamma_exp);
	set_float(f->p_saturation, f->saturation);
	set_float(f->p_vibrance, f->vibrance);
	set_float(f->p_temperature, f->temperature);
	set_float(f->p_tint, f->tint);

	obs_source_process_filter_end(f->source, f->effect, 0, 0);
}

/* ------------------------------------------------------------------------- */
/* Registration                                                              */
/* ------------------------------------------------------------------------- */

static struct obs_source_info reference_color_filter = {
	.id = PLUGIN_ID,
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = rc_get_name,
	.create = rc_create,
	.destroy = rc_destroy,
	.get_defaults = rc_defaults,
	.get_properties = rc_properties,
	.update = rc_update,
	.video_render = rc_video_render,
};

bool obs_module_load(void)
{
	obs_register_source(&reference_color_filter);
	return true;
}
