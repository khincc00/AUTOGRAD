/*
 * Headless smoke test for the Reference Color Match filter.
 *
 * Loads libobs from an OBS 33.0.1 install, opens this plugin and OBS's
 * image-source plugin, applies the filter to a source, and checks the rendered
 * center pixel.
 *
 * Usage:
 *   smoke_test <plugin-location> [obsroot=<dir>] [key=value ...]
 *     plugin-location     macOS: the obs-reference-color.plugin bundle
 *                         Windows: the staged folder (contains the DLL and data)
 *     obsroot=<dir>       OBS install root (default: /Applications/OBS.app on macOS;
 *                         required on Windows, e.g. the extracted OBS zip)
 *     ref=<image|->      reference image, or none
 *     src=<image|->      source image, or a solid blue color source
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

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define SEP "\\"
#define DEFAULT_OBS_ROOT ""
#else
#include <dlfcn.h>
#define SEP "/"
#define DEFAULT_OBS_ROOT "/Applications/OBS.app"
#endif

#define W 1280
#define H 720

/* Lua mode: the plugin argument is a .lua script instead of the plugin bundle/folder. */
static bool is_lua_script(const char *path)
{
	const size_t n = strlen(path);
	return n > 4 && strcmp(path + n - 4, ".lua") == 0;
}

typedef void (*scripting_set_module_fn)(obs_module_t *);
typedef bool (*scripting_load_fn)(void);
typedef void *(*script_create_fn)(const char *, obs_data_t *);

/* Loads OBS's Lua scripting module from the OBS install, then runs the script. */
static bool load_lua_script(const char *root, const char *script)
{
	char path[1024];
	scripting_set_module_fn set_module;
	scripting_load_fn load;
	script_create_fn create;

#if defined(_WIN32)
	snprintf(path, sizeof(path), "%s" SEP "bin" SEP "64bit" SEP "obs-scripting.dll", root);
	HMODULE h = LoadLibraryA(path);
	if (!h) {
		fprintf(stderr, "LoadLibrary failed: %s\n", path);
		return false;
	}
	set_module = (scripting_set_module_fn)GetProcAddress(h, "obs_scripting_set_module");
	load = (scripting_load_fn)GetProcAddress(h, "obs_scripting_load");
	create = (script_create_fn)GetProcAddress(h, "obs_script_create");
#else
	snprintf(path, sizeof(path), "%s/Contents/Frameworks/obs-scripting.dylib", root);
	void *h = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
	if (!h) {
		fprintf(stderr, "dlopen failed: %s\n", dlerror());
		return false;
	}
	set_module = (scripting_set_module_fn)dlsym(h, "obs_scripting_set_module");
	load = (scripting_load_fn)dlsym(h, "obs_scripting_load");
	create = (script_create_fn)dlsym(h, "obs_script_create");
#endif
	if (!set_module || !load || !create) {
		fprintf(stderr, "obs-scripting exports not found\n");
		return false;
	}

	set_module(NULL);
	if (!load()) {
		fprintf(stderr, "obs_scripting_load failed\n");
		return false;
	}
	if (!create(script, NULL)) {
		fprintf(stderr, "obs_script_create failed: %s\n", script);
		return false;
	}
	return true;
}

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

static bool open_module(const char *bin, const char *data)
{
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

/* Locates OBS's libraries and resources, and this plugin's binary and data, for the current platform. */
static bool load_modules(const char *root, const char *plugin, char *graphics, size_t graphics_size)
{
	char bin[1024], data[1024], res[1024];

#if defined(_WIN32)
	char dll_dir[1024];
	snprintf(dll_dir, sizeof(dll_dir), "%s" SEP "bin" SEP "64bit", root);
	SetDllDirectoryA(dll_dir);

	snprintf(res, sizeof(res), "%s" SEP "data" SEP "libobs" SEP, root);
	snprintf(graphics, graphics_size, "%s" SEP "bin" SEP "64bit" SEP "libobs-d3d11.dll", root);
	snprintf(bin, sizeof(bin), "%s" SEP "core" SEP "image-source" SEP "image-source.dll", root);
	snprintf(data, sizeof(data), "%s" SEP "core" SEP "image-source" SEP "data", root);
	obs_add_data_path(res);
	if (!open_module(bin, data))
		return false;

	if (is_lua_script(plugin))
		return load_lua_script(root, plugin);
	snprintf(bin, sizeof(bin), "%s" SEP "obs-reference-color.dll", plugin);
	snprintf(data, sizeof(data), "%s" SEP "data", plugin);
	return open_module(bin, data);
#else
	snprintf(res, sizeof(res), "%s/Contents/Frameworks/libobs.framework/Versions/A/Resources/", root);
	snprintf(graphics, graphics_size, "%s/Contents/Frameworks/libobs-metal.dylib", root);
	obs_add_data_path(res);

	snprintf(bin, sizeof(bin), "%s/Contents/PlugIns/image-source.plugin/Contents/MacOS/image-source", root);
	snprintf(data, sizeof(data), "%s/Contents/PlugIns/image-source.plugin/Contents/Resources", root);
	if (!open_module(bin, data))
		return false;

	if (is_lua_script(plugin))
		return load_lua_script(root, plugin);
	snprintf(bin, sizeof(bin), "%s/Contents/MacOS/obs-reference-color", plugin);
	snprintf(data, sizeof(data), "%s/Contents/Resources", plugin);
	return open_module(bin, data);
#endif
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr,
			"usage: %s <plugin-location> [obsroot= ref= src= brightness= saturation= temperature= probe= expect= tol=]\n",
			argv[0]);
		return 2;
	}
	const char *plugin = argv[1];
	const char *root = opt("obsroot", DEFAULT_OBS_ROOT, argc, argv);
	const char *ref = opt("ref", "-", argc, argv);
	const char *src = opt("src", "-", argc, argv);
	const int brightness = atoi(opt("brightness", "0", argc, argv));
	const int saturation = atoi(opt("saturation", "100", argc, argv));
	const int temperature = atoi(opt("temperature", "0", argc, argv));
	const char *expect = opt("expect", NULL, argc, argv);
	const float probe = (float)atof(opt("probe", "0.5", argc, argv));
	const int tol = atoi(opt("tol", "4", argc, argv));

	if (!root[0]) {
		fprintf(stderr, "obsroot=<dir> is required on this platform\n");
		return 2;
	}

	g_probe = probe;

	if (!obs_startup("en-US", NULL, NULL)) {
		fprintf(stderr, "obs_startup failed\n");
		return 1;
	}

	char graphics[1024];
	if (!load_modules(root, plugin, graphics, sizeof(graphics))) {
		obs_shutdown();
		return 1;
	}

	/* Try output formats in order. Software renderers (Windows CI runners use WARP)
	 * may not support GPU color conversion, so fall back to plain RGBA. */
	static const struct {
		enum video_format format;
		bool gpu_conversion;
	} attempts[] = {
		{VIDEO_FORMAT_NV12, true},
		{VIDEO_FORMAT_NV12, false},
		{VIDEO_FORMAT_I420, false},
		{VIDEO_FORMAT_RGBA, false},
	};

	bool video_ok = false;
	for (size_t i = 0; i < sizeof(attempts) / sizeof(attempts[0]) && !video_ok; i++) {
		struct obs_video_info ovi = {0};
		ovi.graphics_module = graphics;
		ovi.fps_num = 30;
		ovi.fps_den = 1;
		ovi.base_width = W;
		ovi.base_height = H;
		ovi.output_width = W;
		ovi.output_height = H;
		ovi.output_format = attempts[i].format;
		ovi.colorspace = VIDEO_CS_709;
		ovi.range = VIDEO_RANGE_PARTIAL;
		ovi.scale_type = OBS_SCALE_BILINEAR;
		ovi.adapter = 0;
		ovi.gpu_conversion = attempts[i].gpu_conversion;

		const int rc = obs_reset_video(&ovi);
		fprintf(stderr, "obs_reset_video format=%d gpu_conversion=%d -> %d\n", (int)attempts[i].format,
			(int)attempts[i].gpu_conversion, rc);
		video_ok = (rc == OBS_VIDEO_SUCCESS);
	}

	if (!video_ok) {
		fprintf(stderr, "obs_reset_video failed for all formats (graphics: %s)\n", graphics);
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
	const char *filter_id = is_lua_script(plugin) ? "reference_color_lua" : "reference_color_filter";
	obs_source_t *filter = obs_source_create(filter_id, "test-filter", fs, NULL);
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
