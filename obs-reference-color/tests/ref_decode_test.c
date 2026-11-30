/*
 * Decodes a reference image with the plugin's own loader and checks the center pixel.
 * No GPU needed, so it runs on hosted CI runners. Covers the stb_image path on Windows
 * (including UTF-8 file names) and the ImageIO path on macOS.
 *
 * Usage: ref_decode_test <image> R,G,B [tol]
 */
#include "../src/reference_color.c"
#include <stdlib.h>

static int run_decode_test(const char *path, const char *expect, int tol)
{
	unsigned er = 0, eg = 0, eb = 0;
	if (sscanf(expect, "%u,%u,%u", &er, &eg, &eb) != 3) {
		fprintf(stderr, "bad expected color: %s\n", expect);
		return 2;
	}

	uint32_t w = 0, h = 0;
	uint8_t *buf = read_reference_rgba(path, &w, &h);
	if (!buf) {
		printf("decode FAILED: %s\n", path);
		return 1;
	}

	const uint8_t *px = buf + ((size_t)(h / 2) * w + w / 2) * 4;
	const int dr = abs((int)px[0] - (int)er);
	const int dg = abs((int)px[1] - (int)eg);
	const int db = abs((int)px[2] - (int)eb);
	const bool ok = dr <= tol && dg <= tol && db <= tol;

	printf("decoded %ux%u center_rgb=%u,%u,%u expected=%u,%u,%u -> %s\n", (unsigned)w, (unsigned)h, px[0], px[1],
	       px[2], er, eg, eb, ok ? "PASS" : "FAIL");
	bfree(buf);
	return ok ? 0 : 1;
}

#if defined(_WIN32)
/* Windows: take wide argv and pass UTF-8 to the loader, the same way OBS does. */
int wmain(int argc, wchar_t **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: ref_decode_test <image> R,G,B [tol]\n");
		return 2;
	}
	char utf8[4096];
	if (!WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, utf8, (int)sizeof(utf8), NULL, NULL)) {
		fprintf(stderr, "path conversion failed\n");
		return 2;
	}
	char expect[64];
	WideCharToMultiByte(CP_UTF8, 0, argv[2], -1, expect, (int)sizeof(expect), NULL, NULL);
	const int tol = argc > 3 ? _wtoi(argv[3]) : 4;
	return run_decode_test(utf8, expect, tol);
}
#else
int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: %s <image> R,G,B [tol]\n", argv[0]);
		return 2;
	}
	const int tol = argc > 3 ? atoi(argv[3]) : 4;
	return run_decode_test(argv[1], argv[2], tol);
}
#endif
