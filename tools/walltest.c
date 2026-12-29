/* Tests the clocks of a wall (fw/src/wall.c) on a PC, one badge below another:
 *   gcc -Wall -fsanitize=address,undefined -Ifw/src -o /tmp/walltest tools/walltest.c -lm && /tmp/walltest
 * The time in a packet is up to 40 ms old when it is sent, and waits up to 12 ms in the receiver; many get lost, the clocks run unevenly fast. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../fw/src/wall.c"

static double run(double loss, double ppm, uint32_t start, int restart)
{
	uint8_t adv[31];
	double worst = 0;
	wall = (wall_t){ 2, 3, 15 };
	wall_scene = 0x1234;
	wall_reset();
	double base = 5000;
	for (int ms = 0; ms < 600000; ms += 100) {
		if (restart && ms == 300000)
			base = -300000 + 700; // the top badge was switched off and on
		// listens 1.2 s; before the first setting all the time, later every 9.5 s
		int on = !wall_state.synced || ms % 9500 < 1200;
		double sent = ms + rand() % 40, got = sent + 1 + rand() % 12; // on the air; read by the receiver
		if (on && rand() / (double)RAND_MAX > loss) {
			wall_t me = wall; int32_t o = off; uint8_t sy = wall_state.synced;
			wall.place = 1; off = 0;
			int n = wall_adv_build(adv, (uint32_t)(int64_t)(base + ms));
			wall = me; off = o; wall_state.synced = sy;
			assert(wall_adv_heard(adv, n, start + (uint32_t)(got * (1 + ppm / 1e6))));
		}
		int settled = ms > 60000 && (!restart || ms < 300000 || ms > 360000);
		if (settled) {
			double e = (int32_t)(wall_time(start + (uint32_t)(ms * (1 + ppm / 1e6))) - (uint32_t)(int64_t)(base + ms));
			if (e < 0) e = -e;
			if (e > worst) worst = e;
		}
	}
	return worst;
}

int main(void)
{
	uint8_t b[40];
	srand(1);
	for (int i = 0; i < 300000; i++) { // noise
		int len = rand() % 32;
		for (int k = 0; k < len; k++) b[k] = rand();
		if (i & 1) memcpy(b, head, len < 11 ? len : 11);
		wall_adv_heard(b, len, i);
	}
	struct { double loss, ppm; uint32_t start; int restart; } t[] = {
		{ 0, 0, 0, 0 }, { .5, 300, 0xfffe0000u, 0 }, { .8, -300, 7, 0 }, { .5, 1000, 7, 0 }, { .5, 300, 7, 1 } };
	for (unsigned i = 0; i < sizeof(t) / sizeof(*t); i++) {
		double w = run(t[i].loss, t[i].ppm, t[i].start, t[i].restart);
		printf("%2.0f %% lost, clocks %5.0f ppm apart%s: at worst %.0f ms apart\n", t[i].loss * 100, t[i].ppm,
				t[i].restart ? ", top badge restarted" : "", w);
		assert(w < 45);
	}
	return 0;
}
