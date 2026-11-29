/*
 * Headless smoke test for the Reference Color Match filter.
 *
 * Loads libobs from OBS.app, opens this plugin and OBS's image-source plugin,
 * applies the filter to a source, and checks the rendered center pixel.
 *
 * Usage:
 *   smoke_test <plugin-bundle> [key=value ...]
 *     ref=<image|->        reference image, or none
 *     src=<image|->       source image, or a solid blue color source
 *     brightness=<int>    filter brightness (-100..100)
 *     saturation=<int>    filter saturation (0..200, 100 = neutral)
 *     temperature=<int>   filter temperature (-100..100)
 *     probe=<0..1>        horizontal position of the sampled pixel (default 0.5)
 *     expect=R,G,B        expected center pixel
 *     tol=<int>           tolerance per channel (default 4)
 *
 * Exit code 0 if the pixel is within tolerance (or no expect was given), 1 otherwise.
 */

#include <obs.h>
#include <util/platform.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OBS_APP "/Applications/OBS.app"
#define OBS_FRAMEWORK_RES OBS_APP "/Contents/Frameworks/libobs.framework/Versions/A/Resources/"
#define IMAGE_SOURCE_BUNDLE OBS_APP "/Contents/PlugIns/image-source.plugin"

#define W 1280
#define H 720

static volatile int g_frames = 0;
static uint8_t g_center[4];

static float g_probe = 0.5f;

static void on_frame(void *param, struct video_data *frame)
{
	(void)param;
	const uint8_t *row = frame->data[0] + (size_t)frame->linesize[0] * (H / 2);
	const uint8_t *px = row + (size_t)(g_probe * (W - 1)) * 4;
	memcpy(g_center, px, 4);
	g_frames++;
}

static bool open_bundle(const char *bundle, const char *name)
{
	char bin[1024], data[1024];
	snprintf(bin, sizeof(bin), "%s/Contents/MacOS/%s", bundle, name);
	snprintf(data, sizeof(data), "%s/Contents/Resources", bundle);

	obs_module_t *mod = NULL;
	int code = obs_open_module(&mod, bin, data);
	if (code != MODULE_SUCCESS) {
		fprintf(stderr, "obs_open_module failed (%d): %s\n", code, bin);
		return false;
	}
	return obs_init_module(mod);
}

static const char *opt(const char *key, const char *def, int argc, char **argv)
{
	const size_t klen = strlen(key);
	for (int i = 2; i < argc; i++) {
		if (strncmp(argv[i], key, klen) == 0 && argv[i][klen] == '=')
			return argv[i] + klen + 1;
	}
	return def;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s <plugin-bundle> [ref= src= brightness= saturation= temperature= probe= expect= tol=]\n", argv[0]);
		return 2;
	}
	const char *plugin_bundle = argv[1];
	const char *ref = opt("ref", "-", argc, argv);
	const char *src = opt("src", "-", argc, argv);
	const int brightness = atoi(opt("brightness", "0", argc, argv));
	const int saturation = atoi(opt("saturation", "100", argc, argv));
	const int temperature = atoi(opt("temperature", "0", argc, argv));
	const char *expect = opt("expect", NULL, argc, argv);
	const float probe = (float)atof(opt("probe", "0.5", argc, argv));
	const int tol = atoi(opt("tol", "4", argc, argv));

	g_probe = probe;
	obs_add_data_path(OBS_FRAMEWORK_RES);

	if (!obs_startup("en-US", NULL, NULL)) {
		fprintf(stderr, "obs_startup failed\n");
		return 1;
	}

	struct obs_video_info ovi = {0};
	ovi.graphics_module = OBS_APP "/Contents/Frameworks/libobs-metal.dylib";
	ovi.fps_num = 30;
	ovi.fps_den = 1;
	ovi.base_width = W;
	ovi.base_height = H;
	ovi.output_width = W;
	ovi.output_height = H;
	ovi.output_format = VIDEO_FORMAT_NV12;
	ovi.colorspace = VIDEO_CS_709;
	ovi.range = VIDEO_RANGE_PARTIAL;
	ovi.scale_type = OBS_SCALE_BILINEAR;
	ovi.adapter = 0;
	ovi.gpu_conversion = true;

	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) {
		fprintf(stderr, "obs_reset_video failed\n");
		obs_shutdown();
		return 1;
	}

	if (!open_bundle(IMAGE_SOURCE_BUNDLE, "image-source") || !open_bundle(plugin_bundle, "obs-reference-color")) {
		obs_shutdown();
		return 1;
	}

	/* Source: a solid blue color, or an image file. */
	obs_source_t *source;
	if (strcmp(src, "-") != 0) {
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "file", src);
		source = obs_source_create("image_source", "test-source", s, NULL);
		obs_data_release(s);
	} else {
		obs_data_t *s = obs_data_create();
		obs_data_set_int(s, "color", (long long)0xFFFF0000u); /* 0xAABBGGRR, blue */
		obs_data_set_int(s, "width", W);
		obs_data_set_int(s, "height", H);
		source = obs_source_create("color_source", "test-source", s, NULL);
		obs_data_release(s);
	}
	if (!source) {
		fprintf(stderr, "failed to create source\n");
		obs_shutdown();
		return 1;
	}

	/* The source is the program output directly; no scene needed. */
	obs_set_output_source(0, source);

	obs_data_t *fs = obs_data_create();
	if (strcmp(ref, "-") != 0) {
		obs_data_set_string(fs, "reference_path", ref);
		obs_data_set_bool(fs, "match_enabled", true);
	} else {
		obs_data_set_bool(fs, "match_enabled", false);
	}
	obs_data_set_int(fs, "brightness", brightness);
	obs_data_set_int(fs, "saturation", saturation);
	obs_data_set_int(fs, "temperature", temperature);
	obs_source_t *filter = obs_source_create("reference_color_filter", "test-filter", fs, NULL);
	obs_data_release(fs);

	if (!filter) {
		fprintf(stderr, "failed to create reference_color_filter\n");
		obs_shutdown();
		return 1;
	}
	obs_source_filter_add(source, filter);

	struct video_scale_info vsi = {0};
	vsi.format = VIDEO_FORMAT_RGBA;
	vsi.width = W;
	vsi.height = H;
	vsi.range = VIDEO_RANGE_FULL;
	vsi.colorspace = VIDEO_CS_SRGB;
	obs_add_raw_video_callback(&vsi, on_frame, NULL);

	/* Let the video thread render enough frames for the statistics to settle. */
	os_sleep_ms(3000);

	int status = 0;
	printf("frames=%d center_rgb=%u,%u,%u", g_frames, g_center[0], g_center[1], g_center[2]);
	if (expect) {
		unsigned er = 0, eg = 0, eb = 0;
		if (sscanf(expect, "%u,%u,%u", &er, &eg, &eb) == 3) {
			const int dr = abs((int)g_center[0] - (int)er);
			const int dg = abs((int)g_center[1] - (int)eg);
			const int db = abs((int)g_center[2] - (int)eb);
			const bool ok = dr <= tol && dg <= tol && db <= tol && g_frames > 0;
			printf(" expected=%u,%u,%u tol=%d -> %s", er, eg, eb, tol, ok ? "PASS" : "FAIL");
			status = ok ? 0 : 1;
		}
	}
	printf("\n");

	obs_remove_raw_video_callback(on_frame, NULL);
	obs_set_output_source(0, NULL);
	obs_source_filter_remove(source, filter);
	obs_source_release(filter);
	obs_source_release(source);
	os_sleep_ms(200);
	obs_shutdown();
	return status;
}
