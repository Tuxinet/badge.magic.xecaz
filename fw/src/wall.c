#include <string.h>
#include "wall.h"

static const uint8_t head[] = { 2, 0x01, 0x04, 14, 0xff, 0xff, 0xff, 'x', 'b', 'w', 1 };

wall_t wall;
wall_state_t wall_state;
uint16_t wall_scene;

static int32_t off, best; // wall time minus own time
static uint32_t since;
static uint8_t n;

#define DELAY_MS   (4)    // what even the fastest packet takes
#define FIRST_MS   (1500) // collect for so long before the first setting
#define WINDOW_MS  (6000) // ... and before each later correction
#define JUMP_MS    (60)   // further off than this: set, do not creep

int wall_ok(const wall_t *w)
{
	return w->count >= 2 && w->count <= WALL_MAX && w->place >= 1
			&& w->place <= w->count && w->pitch >= 11 && w->pitch <= 40;
}

void wall_reset(void)
{
	off = 0;
	n = 0;
	memset(&wall_state, 0, sizeof(wall_state));
}

void wall_set_scene(const uint8_t *d, uint32_t len)
{
	uint32_t a = 1, b = 0;
	while (len--) {
		a = (a + *d++) % 251;
		b = (b + a) % 251;
	}
	wall_scene = a | (b << 8);
}

uint32_t wall_time(uint32_t local)
{
	return local + off;
}

int wall_adv_build(uint8_t *adv, uint32_t local)
{
	uint32_t t = wall_time(local);
	memcpy(adv, head, sizeof(head));
	adv[11] = wall_scene;
	adv[12] = wall_scene >> 8;
	adv[13] = wall.place | (wall_state.synced || wall.place == 1 ? 0x80 : 0);
	adv[14] = t;
	adv[15] = t >> 8;
	adv[16] = t >> 16;
	adv[17] = t >> 24;
	return WALL_ADV_LEN;
}

/* A packet waits in the sender until its turn on the air and in the receiver
 * until the picture being drawn is finished, so the time in it is always a
 * little old. Of the packets in a window the one that looks newest waited
 * least; that one counts. */
int wall_adv_heard(const uint8_t *adv, int len, uint32_t local)
{
	if (len != WALL_ADV_LEN || memcmp(adv, head, sizeof(head)))
		return 0;
	int place = adv[13] & 0x7f;
	if (!(adv[13] & 0x80) || !place || place >= wall.place
			|| (adv[11] | (adv[12] << 8)) != wall_scene)
		return 1;
	uint32_t t = adv[14] | (adv[15] << 8) | ((uint32_t)adv[16] << 16)
			| ((uint32_t)adv[17] << 24);
	int32_t d = (int32_t)(t - local);

	wall_state.heard++;
	if (!n || local - since > 4 * WINDOW_MS) {
		best = d;
		since = local;
		n = 0;
	} else if (d - best > 0) {
		best = d;
	}
	if (n < 255)
		n++;
	if (n < 3 || local - since < (wall_state.synced ? WINDOW_MS : FIRST_MS))
		return 1;
	int32_t e = best + DELAY_MS - off;
	if (!wall_state.synced || e > JUMP_MS || e < -JUMP_MS)
		off += e;
	else
		off += e / 2;
	wall_state.err = e > 32767 ? 32767 : e < -32768 ? -32768 : e;
	wall_state.synced = 1;
	wall_state.when = local;
	n = 0;
	return 1;
}
