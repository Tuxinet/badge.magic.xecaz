/* Runs the badge's effects engine (fw/src/fx.c) on a PC: fxsim SCENE.bin FPS SECONDS [BADGES PITCH] > frames.raw
 * (one byte per LED, 44 x 11 per picture; with BADGES > 1 the pictures of all of them, top first). Used by tools/fxscene.py --preview. */
#include <stdio.h>
#include <stdlib.h>
#include "fx.h"

// 255 * (level / 15) to the power of 1 / 2.2
static const unsigned char seen[16] = { 0, 74, 102, 123, 140, 155, 168, 180, 192, 202, 212, 221, 230, 239, 247, 255 };

int main(int argc, char **argv)
{
	static uint8_t scene[65536], out[FX_W * FX_H];
	if (argc < 4)
		return 2;
	FILE *f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	size_t len = fread(scene, 1, sizeof(scene), f);
	fclose(f);
	if (fx_init(scene, len)) {
		fprintf(stderr, "the engine refuses this scene\n");
		return 1;
	}
	int fps = atoi(argv[2]), n = (int)(atof(argv[3]) * fps);
	int badges = argc > 5 ? atoi(argv[4]) : 1, pitch = argc > 5 ? atoi(argv[5]) : 11;
	for (int b = 1; b <= badges; b++) { // one after the other: each starts afresh
		if (badges > 1)
			fx_wall(b, badges, pitch);
		for (int i = 0; i < n; i++) {
			if (getenv("POKE") && i == atoi(getenv("POKE")))
				fx_poke();
			fx_frame((badges > 1 ? 0 : 1000) + i * 1000 / fps, out);
			if (getenv("FINE")) // brightness as the eye sees it, 0..255
				for (int k = 0; k < FX_W * FX_H && !fx_fine; k++)
					out[k] = seen[out[k] & 15];
			else if (fx_fine)
				for (int k = 0; k < FX_W * FX_H; k++)
					out[k] >>= 4;
			fwrite(out, 1, sizeof(out), stdout);
		}
	}
	return 0;
}
