#include <string.h>
#include "peers.h"
#include "fx.h"
#include "font8x11.h"

/* Advertisement: flags, then manufacturer data with the company number for
 * tests (0xffff), the mark "xbp", a version and the name. */
static const uint8_t mark[] = { 0xff, 0xff, 0xff, 'x', 'b', 'p', 1 };

peer_t peers[PEERS_MAX];

static char text[PEER_NAME_MAX + 5]; // "Hi " name "!"
static uint8_t active, ended_once;
static uint32_t started, ended;

int peer_name_clean(char *dst, const uint8_t *src, int len)
{
	int n = 0;
	for (int i = 0; i < len && n < PEER_NAME_MAX && src[i]; i++)
		if (src[i] >= ' ' && src[i] <= '~')
			dst[n++] = src[i];
	while (n && dst[n - 1] == ' ')
		n--;
	dst[n] = 0;
	return n;
}

int peer_adv_build(uint8_t *adv, const char *name)
{
	int n = strlen(name);
	if (n > PEER_NAME_MAX)
		n = PEER_NAME_MAX;
	adv[0] = 2;
	adv[1] = 0x01; // flags: no classic Bluetooth
	adv[2] = 0x04;
	adv[3] = sizeof(mark) + n;
	memcpy(adv + 4, mark, sizeof(mark));
	memcpy(adv + 4 + sizeof(mark), name, n);
	return 4 + sizeof(mark) + n;
}

int peer_adv_parse(const uint8_t *adv, int len, char *name)
{
	int i = 0;
	while (i < len) {
		int l = adv[i]; // of what follows
		if (!l || i + 1 + l > len)
			return 0;
		if (l > (int)sizeof(mark) && !memcmp(adv + i + 1, mark, sizeof(mark)))
			return peer_name_clean(name, adv + i + 1 + sizeof(mark),
					l - sizeof(mark)) > 0;
		i += 1 + l;
	}
	return 0;
}

void peer_heard(uint32_t now, const uint8_t *addr, int rssi, const char *name)
{
	peer_t *p = 0, *old = &peers[0];
	for (int i = 0; i < PEERS_MAX; i++) {
		peer_t *q = &peers[i];
		if (q->used && !memcmp(q->addr, addr, 6)) {
			p = q;
			break;
		}
		if (old->used && (!q->used || now - q->seen > now - old->seen))
			old = q;
	}
	if (!p || now - p->seen > PEER_GONE_MS) {
		if (!p)
			p = old; // a free place, or the one not heard for longest
		memset(p, 0, sizeof(*p));
		memcpy(p->addr, addr, 6);
		p->used = 1;
		p->rssi16 = rssi * 16;
	}
	p->rssi16 += (rssi * 16 - p->rssi16) / 4;
	p->seen = now;
	if (p->hits < 255)
		p->hits++;
	strncpy(p->name, name, PEER_NAME_MAX);
	p->name[PEER_NAME_MAX] = 0;
	if (p->rssi16 < PEER_FAR_DBM * 16)
		p->greeted = 0;
}

static void greet_next(uint32_t now)
{
	if (ended_once && now - ended < GREET_GAP_MS)
		return;
	for (int i = 0; i < PEERS_MAX; i++) {
		peer_t *p = &peers[i];
		if (!p->used || p->greeted || p->hits < 3
				|| p->rssi16 < PEER_NEAR_DBM * 16 || now - p->seen > 10000)
			continue;
		p->greeted = 1;
		strcpy(text, "Hi ");
		strcat(text, p->name);
		strcat(text, "!");
		active = 1;
		started = now;
		return;
	}
}

int peers_draw(uint32_t now, uint8_t *lv)
{
	if (!active)
		greet_next(now);
	if (!active)
		return 0;
	int w = strlen(text) * 8;
	int first = (int)((now - started) / GREET_LED_MS) - FX_W + 1; // text column at the left edge
	if (first >= w) {
		active = 0;
		ended = now;
		ended_once = 1;
		return 0;
	}
	for (int x = 0; x < FX_W; x++) {
		int c = first + x;
		const uint8_t *g = c >= 0 && c < w ? font8x11[text[c >> 3] - ' '] : 0;
		for (int y = 0; y < FX_H; y++)
			lv[y * FX_W + x] = g && (g[y] & (0x80 >> (c & 7))) ? 15 : 0;
	}
	return 1;
}
