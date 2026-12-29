/* Tests fw/src/peers.c on a PC:
 *   gcc -Wall -fsanitize=address,undefined -Ifw/src -o /tmp/peerstest tools/peerstest.c fw/src/peers.c && /tmp/peerstest */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fx.h"
#include "peers.h"

static uint8_t lv[FX_W * FX_H];

static int run(uint32_t *t, uint32_t ms) // how many pictures showed a greeting
{
	int n = 0;
	for (uint32_t e = *t + ms; *t != e; *t += 10)
		n += peers_draw(*t, lv);
	return n;
}

int main(int argc, char **argv)
{
	uint8_t adv[PEER_ADV_MAX], a[6] = { 1, 2, 3, 4, 5, 6 };
	char name[PEER_NAME_MAX + 1];
	uint32_t t = 0xffffff00u; // the clock wraps during the test
	t -= t % 10;

	// there and back, the longest name too
	int n = peer_adv_build(adv, "Atluxity");
	assert(n <= PEER_ADV_MAX && peer_adv_parse(adv, n, name) && !strcmp(name, "Atluxity"));
	n = peer_adv_build(adv, "0123456789abcdefXYZ");
	assert(n <= PEER_ADV_MAX && peer_adv_parse(adv, n, name) && !strcmp(name, "0123456789abcdef"));
	for (int k = 0; k < n; k++) // cut short: refused
		assert(!peer_adv_parse(adv, k, name));
	n = peer_adv_build(adv, "\x01\xff");
	assert(!peer_adv_parse(adv, n, name));

	// noise must neither crash nor leave a name that cannot be shown
	srand(1);
	for (int k = 0; k < 2000000; k++) {
		int len = rand() % 32;
		uint8_t *b = malloc(len ? len : 1);
		if (k & 1) {
			uint8_t good[PEER_ADV_MAX];
			int g = peer_adv_build(good, "0123456789abcdef");
			memcpy(b, good, len < g ? len : g);
			for (int i = g; i < len; i++) b[i] = rand();
			if (len) b[rand() % len] = rand();
		} else
			for (int i = 0; i < len; i++) b[i] = rand();
		if (peer_adv_parse(b, len, name)) {
			assert(strlen(name) && strlen(name) <= PEER_NAME_MAX);
			for (char *c = name; *c; c++) assert(*c >= ' ' && *c <= '~');
		}
		free(b);
	}

	// far away: no greeting
	for (int i = 0; i < 20; i++) peer_heard(t, a, -98, "Far");
	assert(run(&t, 5000) == 0);
	// comes near: one greeting, not a second one while it stays
	for (int i = 0; i < 30; i++) peer_heard(t, a, -45, "Atluxity");
	int shown = run(&t, 20000);
	assert(shown == (12 * 8 + FX_W - 1) * 8);
	// as weak as a badge a metre away: greeted all the same
	uint8_t w[6] = { 7 };
	for (int i = 0; i < 3; i++) peer_heard(t, w, -88, "Atluxity");
	assert(run(&t, 20000) == shown);
	for (int i = 0; i < 30; i++) { peer_heard(t, a, -45, "Atluxity"); assert(run(&t, 4000) == 0); }
	// out of hearing for a minute: not again; for more than two: greeted again
	run(&t, 60000);
	for (int i = 0; i < 3; i++) peer_heard(t, a, -45, "Atluxity");
	assert(run(&t, 20000) == 0);
	run(&t, 130000);
	for (int i = 0; i < 3; i++) peer_heard(t, a, -45, "Atluxity");
	assert(run(&t, 20000) == shown);
	// a flood of made-up badges: greetings keep their distance
	run(&t, 60000);
	uint32_t from = t; int starts = 0, was = 0;
	while (t - from < 300000) {
		for (int i = 0; i < 6; i++) a[i] = rand();
		for (int i = 0; i < 4; i++) peer_heard(t, a, -40, "Spam");
		int d = peers_draw(t, lv);
		starts += d && !was; was = d; t += 10;
	}
	printf("greetings in 5 minutes of flood: %d\n", starts);
	assert(starts <= 300 / 15);
	run(&t, 100000);
	// what it looks like
	a[0] = 9; for (int i = 0; i < 3; i++) peer_heard(t, a, -40, "Atluxity");
	assert(peers_draw(t, lv));
	t += 60 * GREET_LED_MS; assert(peers_draw(t, lv));
	for (int y = 0; y < FX_H; y++) { for (int x = 0; x < FX_W; x++) putchar(lv[y * FX_W + x] ? '#' : ' '); puts("|"); }
	puts("all fine");
	return 0;
}
