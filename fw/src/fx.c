/* speed matters more than size here: this is drawn up to 60 times a second */
#pragma GCC optimize("O2")
#include <string.h>
#include "fx.h"

/* On the badge the drawing loop runs from RAM: code in the flash executes
 * several times slower (measured 2026-12-29: about 6 us per point). */
#ifdef __riscv
#define FX_RAM __attribute__((section(".highcode"), noinline))
#else
#define FX_RAM
#endif
/* Without the Bluetooth library there is RAM to spare: then the small helpers
 * and the sine table live there too. With it there is neither the RAM nor the
 * flash for the show of fx_solid.h. */
#ifndef BADGE_RADIO
#define FX_SOLID
#endif
#if defined(__riscv) && defined(FX_SOLID)
#define FX_RAM2 FX_RAM
#define FX_TAB __attribute__((section(".data.fx_tab")))
#else
#define FX_RAM2
#define FX_TAB const
#endif
/* The loops of the single steps are too many to stay in RAM together. They
 * share one place there: group g is copied in from the flash when a step
 * needs it (the linker file has the groups, need_code() copies). A loop may
 * call only what is FX_RAM2 or in its own group. */
#if defined(__riscv) && defined(FX_SOLID)
#define FX_OVL(g) __attribute__((section(".ovl" #g), noinline))
#else
#define FX_OVL(g) FX_RAM
#endif
#include "fx_tab.h"

#define STEP_SIZE (20)
enum { K_DARK, K_VIEW, K_BURST, K_MOIRE, K_PLASMA, K_TUNNEL, K_CUBES, K_WAVE, K_HINGE, K_SINE, K_FIRE, K_CHROME, K_DOOM,
	K_TUBE, K_COLUMN, K_DICE, K_LETTERS, K_CLOTH, K_BALLS,
	K_WATER, K_PIPE, K_SATURN, K_BOING, K_CRADLE, K_HILLS, K_STARS, K_BLAZE, K_WAX, K_NOVA };
#ifdef FX_SOLID
#define K_LAST K_NOVA
#else
#define K_LAST K_DOOM
#endif
#define F_TILE (1) // step flag: the picture repeats in every direction
#define F_TWIN (8) // step flag (view): the picture is drawn a second time, turned the other way, and added
#define F_CROSS (16) // step flag (view): the picture flies through from left to right; with F_TWIN the second one from right to left
#define F_PAN (32) // step flag (view): the view starts off the picture's middle and comes to it as it widens
#define F_SCROLL (4) // step flag: the picture on top runs through from right to left
#define F_SHARP (64) // with F_SCROLL: in steps of whole LEDs, so that letters stay sharp
#define F_THROUGH (2) // step flag: what the step drew shows through the picture on top

static const uint8_t *sc;
static uint8_t nimg, nsteps;
static uint8_t cur;         // step being shown
static uint8_t started;
static uint32_t t0;         // when it began, ms
static uint32_t rnd = 0x1234567;
static uint32_t burst_seed;
/* Where the middle of all there is to see lies, in half LEDs below this
 * display's upper edge: FX_H for a badge on its own; in a wall it may lie
 * above or below the display. vh = height of the whole, LEDs. */
static int mh = FX_H, vh = FX_H;
static uint8_t walled;
uint8_t fx_fine;
static volatile uint8_t poked; // KEY2 was pressed
static uint8_t back_to;        // the step that a poke cut short

// glitch: one pattern of disturbed rows, kept for a few pictures
static int8_t g_shift[FX_H];
static uint8_t g_dim[FX_H]; // 0 = untouched, else shift right by this much
static int8_t g_noise, g_roll;
static uint8_t g_active;
static uint32_t g_until, g_burst_left;

static uint32_t rnd_next(void)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 17;
	rnd ^= rnd << 5;
	return rnd;
}

FX_RAM2
static uint32_t hash32(uint32_t x)
{
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

static int rd16(const uint8_t *p) { return (int16_t)(p[0] | (p[1] << 8)); }

// sine of a (1/1024 turns), Q14
FX_RAM2
static int fx_sin(int a)
{
	a &= 1023;
	int i = a >> 2, f = a & 3;
	return fx_sin_tab[i] + (((fx_sin_tab[i + 1] - fx_sin_tab[i]) * f) >> 2);
}
static int fx_cos(int a) { return fx_sin(a + 256); }

// 2^(l/256) in Q16, l from about -12*256 to 12*256
static uint32_t fx_exp2(int l)
{
	int ip = l >> 8, f = l & 255;
	uint32_t m = fx_exp_tab[f >> 2];
	m += ((fx_exp_tab[(f >> 2) + 1] - m) * (f & 3)) >> 2;
	if (ip >= 0)
		return ip > 14 ? 0x7fffffff : m << ip;
	return -ip > 31 ? 0 : m >> -ip;
}

static const uint8_t *img(int i, int *w, int *h)
{
	const uint8_t *e = sc + 4 + i * 4;
	*w = e[0] | ((e[1] >> 6) << 8); // the height's top two bits belong to the width
	*h = e[1] & 63;
	return sc + (e[2] | (e[3] << 8));
}

static inline int pix(const uint8_t *d, int w, int x, int y)
{
	int n = y * w + x;
	return (n & 1) ? (d[n >> 1] & 15) : (d[n >> 1] >> 4);
}

int fx_init(const uint8_t *scene, uint32_t len)
{
	sc = 0;
	if (len < 4 || !scene[1] || scene[0] > 32 || (scene[3] && scene[3] >= scene[1])) // a scene may be without pictures
		return -1;
	uint32_t steps = 4 + scene[0] * 4, end = steps + scene[1] * STEP_SIZE;
	if (end > len)
		return -1;
	for (int i = 0; i < scene[0]; i++) {
		const uint8_t *e = scene + 4 + i * 4;
		uint32_t off = e[2] | (e[3] << 8);
		uint32_t iw = e[0] | ((e[1] >> 6) << 8), ih = e[1] & 63;
		if (!iw || !ih || off < end || off + (iw * ih + 1) / 2 > len)
			return -1;
	}
	for (int i = 0; i < scene[1]; i++) {
		const uint8_t *s = scene + steps + i * STEP_SIZE;
		if (s[0] > K_LAST || !(s[2] | s[3]) || s[19] > scene[0])
			return -1;
		if ((s[0] == K_VIEW || s[0] == K_BURST || s[0] == K_HINGE || s[0] == K_SINE) && s[1] >= scene[0])
			return -1;
		if (s[0] == K_DOOM && s[1] + 4 > scene[0])
			return -1;
		if (s[0] == K_VIEW && (s[15] & F_TILE)) { // repeating needs sides that are powers of two
			const uint8_t *e = scene + 4 + s[1] * 4;
			if ((e[0] & (e[0] - 1)) || (e[1] & (e[1] - 1)) || e[1] > 63)
				return -1;
		}
	}
	sc = scene;
	nimg = scene[0];
	nsteps = scene[1];
	started = 0;
	poked = 0;
	return 0;
}

void fx_poke(void) { poked = 1; }
int fx_step(void) { return cur; }

void fx_wall(int place, int count, int pitch)
{
	walled = count > 1;
	mh = walled ? FX_H - (2 * (place - 1) - (count - 1)) * pitch : FX_H;
	vh = walled ? (count - 1) * pitch + FX_H : FX_H;
	started = 0;
}

/* The picture seen through the display: zoomed by 2^(ls/256), turned
 * clockwise by ang, the display's middle at (px, py) quarter pixels from the
 * picture's middle. Every LED is the average of n x n points. */
static void view_points(const uint8_t *d, int w, int h, int32_t cu, int32_t cv,
		int32_t ic, int32_t is, int n, int gain, int tile, int add, uint8_t *out);

/* add: the result is added to what out already holds (up to full light) */
static void view(const uint8_t *d, int w, int h, int ls, int ang, int px, int py,
		int gain, int tile, int add, uint8_t *out)
{
	if (!add && !tile && !ls && !(ang & 1023) && !px && !py && gain == 16 && w == FX_W && h == FX_H && mh == FX_H) {
		// the picture as it is: no arithmetic needed
		for (int i = 0; i < FX_W * FX_H; i++)
			out[i] = pix(d, w, i, 0);
		return;
	}
	uint32_t inv = fx_exp2(-ls); // picture pixels per LED, Q16
	int n = inv > 0x14000 ? 4 : 2;
	int c = fx_cos(ang), s = fx_sin(ang);
	// one sub step along the display's x and y, in picture pixels Q16
	int32_t ic = (int32_t)(((int64_t)inv * c) >> 14) / n;
	int32_t is = (int32_t)(((int64_t)inv * s) >> 14) / n;
	int32_t cu = (w << 15) + (px << 14), cv = (h << 15) + (py << 14);
	view_points(d, w, h, cu, cv, ic, is, n, gain, tile, add, out);
}

FX_OVL(0)
static void view_points(const uint8_t *d, int w, int h, int32_t cu, int32_t cv,
		int32_t ic, int32_t is, int n, int gain, int tile, int add, uint8_t *out)
{
	int wm = w - 1, hm = h - 1; // for a repeating picture
	int half = n * n / 2, sh = n == 4 ? 4 : 2; // n * n = 1 << sh
	/* how far one LED reaches in the picture, with a pixel to spare: an LED
	 * whose first point lies further outside than this stays dark unseen */
	int32_t a_ic = ic < 0 ? -ic : ic, a_is = is < 0 ? -is : is;
	int32_t reach = (a_ic + a_is) * n + 0x10000;
	int32_t umax = ((int32_t)w << 16) + reach, vmax = ((int32_t)h << 16) + reach;

	for (int y = 0; y < FX_H; y++) {
		for (int x = 0; x < FX_W; x++) {
			// sub steps from the display's middle to this LED's first point, times 2
			int ax = (2 * x - FX_W) * n + 1, ay = (2 * y - mh) * n + 1;
			int sum = 0;
			int32_t u0 = cu + ((ax * ic + ay * is) >> 1);
			int32_t v0 = cv + ((-ax * is + ay * ic) >> 1);
			if (!tile && (u0 < -reach || u0 > umax || v0 < -reach || v0 > vmax)) {
				if (!add)
					out[y * FX_W + x] = 0;
				continue;
			}
			for (int j = 0; j < n; j++) {
				int32_t u = cu + ((ax * ic + (ay + 2 * j) * is) >> 1);
				int32_t v = cv + ((-ax * is + (ay + 2 * j) * ic) >> 1);
				for (int i = 0; i < n; i++) {
					int iu = u >> 16, iv = v >> 16;
					if (tile)
						sum += pix(d, w, iu & wm, iv & hm);
					else if (iu >= 0 && iu < w && iv >= 0 && iv < h)
						sum += pix(d, w, iu, iv);
					u += ic;
					v -= is;
				}
			}
			int l = ((gain == 16 ? sum : sum * gain >> 4) + half) >> sh;
			if (!l && sum && gain > 16)
				l = 1;
			if (add)
				l += out[y * FX_W + x];
			out[y * FX_W + x] = l > 15 ? 15 : l;
		}
	}
}

/* The picture on a door that hangs on a line down the display's middle,
 * seen in perspective. For each of the 2 * FX_W half LED columns: us =
 * where it looks at the picture (1/16 pixel, below 0: nowhere), ks = how
 * many pixels one LED covers upwards there (Q8); for each LED column sh =
 * its light (16 = full). vs, if given: which row of the picture (Q8) is on
 * the display's middle line there, else the picture's middle. Every LED is
 * the average of 2 x 2 points, each taken between two pixels side by side,
 * so that a picture sliding sideways does not jump. */
FX_OVL(0)
static void hinge_points(const uint8_t *d, int w, int h, const int16_t *us,
		const int16_t *ks, const int16_t *vs, const uint8_t *sh, uint8_t *out)
{
	for (int x = 0; x < FX_W; x++) {
		int iu[2], fu[2], kk[2], vm[2];
		for (int i = 0; i < 2; i++) {
			int u = us[2 * x + i];
			iu[i] = u < 0 ? -1 : u >> 4;
			fu[i] = u & 15;
			if (iu[i] >= w)
				iu[i] = -1;
			kk[i] = ks[2 * x + i];
			vm[i] = vs ? vs[2 * x + i] : h * 128;
		}
		for (int y = 0; y < FX_H; y++) {
			int sum = 0;
			for (int k = 0; k < 4; k++) {
				int i = k & 1;
				if (iu[i] < 0)
					continue;
				int dy = 4 * y + 2 * (k >> 1) + 1 - 2 * mh; // quarter LEDs from the middle line
				int iv = (vm[i] + ((dy * kk[i]) >> 2)) >> 8;
				if (iv >= 0 && iv < h) {
					sum += pix(d, w, iu[i], iv) * (16 - fu[i]);
					if (iu[i] + 1 < w)
						sum += pix(d, w, iu[i] + 1, iv) * fu[i];
				}
			}
			int l = (sum * sh[x] + 512) >> 10;
			out[y * FX_W + x] = l > 15 ? 15 : l;
		}
	}
}

/* The same door lying down: it hangs on the display's middle line from
 * left to right. For each of the 2 * FX_H half LED rows: vs = which row of
 * the picture it looks at (1/16 pixel, below 0: none), ks = how many pixels
 * one LED covers sideways there (Q8); for each LED row sh = its light.
 * Every LED is the average of 2 x 2 points, each taken between two pixels
 * one above the other. */
FX_OVL(0)
static void hinge_rows(const uint8_t *d, int w, int h, const int16_t *vs,
		const int16_t *ks, const uint8_t *sh, uint8_t *out)
{
	for (int y = 0; y < FX_H; y++) {
		int iv[2], fv[2], kk[2];
		for (int j = 0; j < 2; j++) {
			int v = vs[2 * y + j];
			iv[j] = v < 0 ? -1 : v >> 4;
			fv[j] = v & 15;
			if (iv[j] >= h)
				iv[j] = -1;
			kk[j] = ks[2 * y + j];
		}
		for (int x = 0; x < FX_W; x++) {
			int sum = 0;
			for (int k = 0; k < 4; k++) {
				int j = k >> 1;
				if (iv[j] < 0)
					continue;
				int dx = 4 * x + 2 * (k & 1) + 1 - 2 * FX_W; // quarter LEDs from the middle
				int iu = (w * 128 + ((dx * kk[j]) >> 2)) >> 8;
				if (iu >= 0 && iu < w) {
					sum += pix(d, w, iu, iv[j]) * (16 - fv[j]);
					if (iv[j] + 1 < h)
						sum += pix(d, w, iu, iv[j] + 1) * fv[j];
				}
			}
			int l = (sum * sh[y] + 512) >> 10;
			out[y * FX_W + x] = l > 15 ? 15 : l;
		}
	}
}

/* Whole root of v. */
static inline __attribute__((always_inline)) uint32_t root(uint32_t v)
{
	uint32_t r = 0, b = 1 << 14;
	while (b) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}
	return r;
}

/* The whole root of v, given the root r of a value close to v: along a row
 * the distance to a point changes little from one LED to the next, so this
 * takes a step or two where root() takes eight rounds. (Measured
 * 2026-12-29: with root() for every point the moire drew only 40 pictures
 * a second.) */
static inline __attribute__((always_inline)) uint32_t root_near(uint32_t r, uint32_t v)
{
	while ((r + 1) * (r + 1) <= v)
		r++;
	while (r * r > v)
		r--;
	return r;
}

/* Two sets of rings around two wandering middles, one laid over the other:
 * where a ring of one meets a gap of the other the LED is lit. Every LED is
 * the average of 2 x 2 points; all lengths are in half LEDs. recip is
 * 256 / ring width. */
FX_OVL(1)
static void moire_points(int c1x, int c1y, int c2x, int c2y, int recip, int level,
		uint8_t *out)
{
	for (int y = 0; y < FX_H; y++) {
		// squared distance and distance of the two points under each
		// other, to middle 0 and middle 1
		uint32_t v00, v01, v10, v11, r00, r01, r10, r11;
		int dy;
		dy = 2 * y - c1y;     v00 = c1x * c1x + dy * dy; r00 = root(v00);
		dy = 2 * y + 1 - c1y; v10 = c1x * c1x + dy * dy; r10 = root(v10);
		dy = 2 * y - c2y;     v01 = c2x * c2x + dy * dy; r01 = root(v01);
		dy = 2 * y + 1 - c2y; v11 = c2x * c2x + dy * dy; r11 = root(v11);
		int n = 0;
		for (int sx = 0; sx < 2 * FX_W; sx++) {
			n += (((r00 * recip) >> 8) ^ ((r01 * recip) >> 8)) & 1;
			n += (((r10 * recip) >> 8) ^ ((r11 * recip) >> 8)) & 1;
			if (sx & 1) {
				out[y * FX_W + (sx >> 1)] = (n * level + 2) >> 2;
				n = 0;
			}
			// one half LED to the right
			int d = 2 * (sx - c1x) + 1;
			v00 += d; r00 = root_near(r00, v00);
			v10 += d; r10 = root_near(r10, v10);
			d = 2 * (sx - c2x) + 1;
			v01 += d; r01 = root_near(r01, v01);
			v11 += d; r11 = root_near(r11, v11);
		}
	}
}

/* A tunnel with chequered walls, seen from inside. Lengths in quarter LEDs.
 * Rings: ring n is a circle around (ox[n], oy[n]) with the squared radius
 * thr[n]; they lie inside each other, the smallest first, and lev[n] is the
 * light of the squares between ring n - 1 and ring n (far away is dark).
 * The small rings sit at the tunnel's far end (fx, fy), the large ones
 * nearer the display's middle: that is the bend of the tunnel.
 * Around: a point's square follows from the side of each of nl lines
 * through the far end it is on.
 * Kept light (the first version drew 57 pictures a second, 12 ms each):
 * along a row the ring a point lies in changes seldom, so the search
 * starts from the last one, and the line tests go on by adding.
 * Every LED is the average of 2 x 2 points. */
#define TUNNEL_RINGS (16)
FX_OVL(1)
static void tunnel_points(int fx, int fy, const int16_t *ox, const int16_t *oy,
		const uint32_t *thr, const uint8_t *lev, int nr, uint32_t par0,
		const int16_t *ls, const int16_t *lc, int nl, uint8_t *out)
{
	for (int sy = 0; sy < 2 * FX_H; sy++) {
		int py = 2 * sy + 1;
		int32_t e[8];
		for (int l = 0; l < nl; l++)
			e[l] = (1 - fx) * ls[l] - (py - fy) * lc[l];
		uint8_t *o = out + (sy >> 1) * FX_W;
		int n = 0, sum = 0;
		for (int sx = 0; sx < 2 * FX_W; sx++) {
			int px = 2 * sx + 1;
			// out of ring n: further out; inside ring n - 1: further in
			while (n < nr) {
				int dx = px - ox[n], dy = py - oy[n];
				if ((uint32_t)(dx * dx + dy * dy) < thr[n])
					break;
				n++;
			}
			while (n > 0) {
				int dx = px - ox[n - 1], dy = py - oy[n - 1];
				if ((uint32_t)(dx * dx + dy * dy) >= thr[n - 1])
					break;
				n--;
			}
			uint32_t par = par0 + n;
			for (int l = 0; l < nl; l++) {
				par ^= (uint32_t)e[l] >> 31;
				e[l] += 2 * ls[l];
			}
			if (par & 1)
				sum += lev[n];
			if (sx & 1) {
				if (sy & 1)
					o[sx >> 1] = (o[sx >> 1] + sum + 2) >> 2;
				else
					o[sx >> 1] = sum; // the upper two points; the lower two follow
				sum = 0;
			}
		}
	}
}

/* A chequered board whose squares are stretched upwards and downwards from
 * the display's middle line by a wave that runs along it: tall squares
 * where the wave is high, flat ones where it is low. Lengths in half LEDs;
 * recip = 256 / side of a square, amp = strength of the wave (256 = the
 * squares' height swings between nothing and double), ph = where the wave
 * is, drift = how far the board has moved sideways. Every LED is the
 * average of 2 x 2 points. */
FX_OVL(1)
static void wave_points(int recip, int amp, int ph, int drift, int level, uint8_t *out)
{
	for (int x = 0; x < FX_W; x++) {
		uint32_t pu[2];
		int g[2];
		for (int i = 0; i < 2; i++) {
			int sx = 2 * x + i;
			// squares per half LED upwards, Q8: fewer where the wave is high
			int s = fx_sin_tab[((sx * 12 + ph) >> 2) & 255]; // Q14
			g[i] = (recip * (256 - ((amp * s) >> 14))) >> 8;
			pu[i] = ((uint32_t)((sx + drift) * recip)) >> 8;
		}
		for (int y = 0; y < FX_H; y++) {
			int n = 0;
			for (int k = 0; k < 4; k++) {
				int dy = 4 * y + 2 * (k >> 1) + 1 - 2 * mh; // quarter LEDs from the middle line
				// + 256 squares, so that the count below the line is not negative
				uint32_t pv = (uint32_t)(((dy * g[k & 1]) >> 1) + (256 << 8)) >> 8;
				n += (pu[k & 1] ^ pv) & 1;
			}
			out[y * FX_W + x] = (n * level + 2) >> 2;
		}
	}
}

/* Plasma: four slow waves added up, one along x, one along y, one
 * slanted and one in rings around a wandering point. Angles in 1/1024
 * turns; ph holds the four phases, k the size of the waves. */
FX_OVL(1)
static void plasma_points(const int32_t *ph, int k, int cx, int cy, int level,
		uint8_t *out)
{
	for (int y = 0; y < FX_H; y++) {
		int dy = 2 * y - cy;
		int yy = y + ((FX_H - mh) >> 1); // the same row of waves on every badge
		uint32_t v = cx * cx + dy * dy, r = root(v); // distance in half LEDs
		for (int x = 0; x < FX_W; x++) {
			if (x) { // one LED to the right
				v += 4 * (2 * (x - 1) - cx) + 4;
				r = root_near(r, v);
			}
			int sum = fx_sin_tab[((x * 5 * k + ph[0]) >> 2) & 255]
				+ fx_sin_tab[((yy * 11 * k + ph[1]) >> 2) & 255]
				+ fx_sin_tab[(((x + 2 * yy) * 3 * k + ph[2]) >> 2) & 255]
				+ fx_sin_tab[(((int)r * 4 * k + ph[3]) >> 2) & 255];
			/* sum is -65536..65536 but seldom far from 0: stretch it, so
			 * that the dark and the bright ends are both reached */
			sum *= 2;
			if (sum > 65535)
				sum = 65535;
			if (sum < -65536)
				sum = -65536;
			out[y * FX_W + x] = ((sum + 65536) * (level + 1)) >> 17;
		}
	}
}

/* Flames that rise from the lower edge of the whole and get thinner upwards.
 * Two layers of soft noise, a coarse and a fine one, move up at different
 * speeds. reach = how high the flames get, LEDs. */
FX_OVL(7)
static void fire_points(uint32_t t, int reach, int speed, int level, uint8_t *out)
{
	for (int y = 0; y < FX_H; y++) {
		int up = (mh + vh - 2 * y - 1) >> 1; // LEDs above the lower edge
		int cool = (up * 256) / reach;
		uint8_t *o = out + y * FX_W;
		uint16_t heat[FX_W];
		for (int k = 0; k < 2; k++) {
			int cw = k ? 3 : 7; // width of a cell, LEDs
			// rows of noise, Q8: cells are taller than wide
			uint32_t v = (up * (k ? 56 : 24)) + (1 << 20) - ((t * speed * (k ? 5 : 3)) >> 6);
			uint32_t row = v >> 8, f = v & 255;
			int a = 0, b = 0;
			for (int x = 0, c = 0, i = cw; x < FX_W; x++, i++) {
				if (i >= cw) { // the next cell: light at its two sides
					i = 0;
					uint32_t s = c * 0x9e3779b1u + k * 77777;
					a = c ? b : (int)((hash32(row * 7919 + s) & 255) * (256 - f)
							+ (hash32((row + 1) * 7919 + s) & 255) * f) >> 8;
					c++;
					s = c * 0x9e3779b1u + k * 77777;
					b = (int)((hash32(row * 7919 + s) & 255) * (256 - f)
							+ (hash32((row + 1) * 7919 + s) & 255) * f) >> 8;
				}
				int n = a + (b - a) * i / cw;
				heat[x] = k ? heat[x] + n : n * 2;
			}
		}
		for (int x = 0; x < FX_W; x++) {
			// 0 .. 765 of noise; hot at the bottom, cold at "reach"
			int l = ((int)heat[x] - 330 + 420 - cool * 5 / 2) * level / 330;
			o[x] = l < 0 ? 0 : l > level ? level : l;
		}
	}
}

/* A walk through a maze in the manner of 1993. Pictures from number st[1] on:
 * the map (16 x 16, 0 = free, else the kind of wall), the script, the imp
 * (four pictures of 12 x 12 side by side: two steps, hit, dead) and the gun;
 * in both, 0 lets the background through and 1 is black. The script: number
 * of places, number of imps, then per place, one every 256 ms, x and y
 * (1/256 cell) and the angle (1/1024 turns), 16 bits each; then per imp its
 * way x0 y0 x1 y1 (1/16 cell) and when it sets out, throws fire and is shot
 * (1/10 s). */
#define D_FOC (28) // LEDs: distance of the eye from the display
#define D_WALL (17) // height of a wall one cell away, LEDs

#ifdef __riscv
#pragma GCC push_options
#pragma GCC optimize("Os")
#endif
static void doom_sprite(const uint8_t *d, int w, int h, int fr, int x0, int y0, int size,
		int dim, int dist, const int16_t *zb, uint8_t *out)
{
	// x0, y0: upper left corner, size: side of the picture, all in 1/16 LED
	if (size < 8)
		return;
	int k = (12 << 12) / size; // picture pixels per 1/16 LED, Q12
	for (int y = y0 < 0 ? 0 : y0 >> 4; y < FX_H && y * 16 < y0 + size; y++) {
		for (int x = x0 < 0 ? 0 : x0 >> 4; x < FX_W && x * 16 < x0 + size; x++) {
			if (dist >= zb[x])
				continue;
			int sum = 0, n = 0;
			for (int j = 0; j < 4; j++) {
				int u = (x * 16 + 4 + (j & 1) * 8 - x0) * k, v = (y * 16 + 4 + (j >> 1) * 8 - y0) * k;
				if (u < 0 || v < 0 || (u >> 12) >= 12 || (v >> 12) >= h)
					continue;
				int q = pix(d, w, (u >> 12) + fr * 12, v >> 12);
				if (q) {
					n++;
					sum += q > 1 ? q : 0;
				}
			}
			uint8_t *o = out + y * FX_W + x;
			*o = (sum * dim / 16 + *o * (4 - n) + 2) >> 2;
		}
	}
}

static void doom(const uint8_t *st, uint32_t t, uint8_t *out)
{
	int w, h, n, ne;
	int16_t zb[FX_W];
	const uint8_t *map = img(st[1], &w, &h), *s = img(st[1] + 1, &w, &h);
	n = s[0];
	ne = s[1];
	int i = t >> 8, f = t & 255;
	if (i > n - 2)
		i = n - 2, f = 256;
	const uint8_t *a = s + 2 + i * 6, *e = s + 2 + n * 6;
	int px = rd16(a) + (((rd16(a + 6) - rd16(a)) * f) >> 8);
	int py = rd16(a + 2) + (((rd16(a + 8) - rd16(a + 2)) * f) >> 8);
	int an = rd16(a + 4) + (((rd16(a + 10) - rd16(a + 4)) * f) >> 8);
	int c = fx_cos(an), sn = fx_sin(an);
	int walk = rd16(a) != rd16(a + 6) || rd16(a + 2) != rd16(a + 8);
	int bob = walk ? fx_sin((int)t * 3 / 2) : 0; // two steps a second and a half
	int hz = 88 + (bob >> 11);
	int shot = 9999; // ms since the last shot
	for (int k = 0; k < ne; k++) {
		int q = (int)t - e[k * 7 + 6] * 100;
		if (q >= 0 && q < shot)
			shot = q;
	}
	int flash = shot < 110;
	for (int x = 0; x < FX_W; x++) {
		int cam = ((2 * x + 1 - FX_W) << 13) / D_FOC; // Q14
		int rx = c - ((sn * cam) >> 14), ry = sn + ((c * cam) >> 14);
		int ax = rx < 0 ? -rx : rx, ay = ry < 0 ? -ry : ry;
		int ddx = (1 << 26) / (ax < 32 ? 32 : ax), ddy = (1 << 26) / (ay < 32 ? 32 : ay); // Q12
		int mx = px >> 8, my = py >> 8, side = 0, kind = 1, dist = 0;
		int sx = ((rx < 0 ? px & 255 : 256 - (px & 255)) * (ddx >> 4)) >> 4;
		int sy = ((ry < 0 ? py & 255 : 256 - (py & 255)) * (ddy >> 4)) >> 4;
		for (int g = 0; g < 32; g++) {
			if (sx < sy) {
				dist = sx, sx += ddx, mx += rx < 0 ? -1 : 1, side = 0;
			} else {
				dist = sy, sy += ddy, my += ry < 0 ? -1 : 1, side = 1;
			}
			kind = pix(map, 16, mx & 15, my & 15);
			if (kind)
				break;
		}
		if (dist < 400)
			dist = 400;
		zb[x] = dist > 0x1fffc ? 0x7fff : dist >> 2; // Q10
		int u = ((side ? px : py) + ((dist >> 4) * (side ? rx : ry) >> 14)) & 255;
		int hh = ((D_WALL * 8) << 12) / dist; // half the wall, 1/16 LED
		int l = (9 << 16) / (dist + 1400); // light, 1/16 levels: the walls stay dim, the imps do not
		if (l > 96)
			l = 96;
		if (side)
			l = l * 6 >> 4;
		if (flash)
			l = l * 2 + 16;
		int seam = u < 16 || u > 240;
		for (int y = 0; y < FX_H; y++) {
			int lo = y * 16 - (hz - hh), hi = hz + hh - y * 16;
			int cov = lo + 16 < hi ? lo + 16 : hi; // how much of the LED is wall, 1/16
			cov = cov > 16 ? 16 : cov < 0 ? 0 : cov;
			int q = l;
			int v = hh ? (lo + 8) * 128 / hh : 0; // 0..255 down the wall
			if (seam)
				q = 0;
			else if (kind == 2 && u > 96 && u < 160 && v > 50 && v < 206)
				q = 176; // a lamp in the wall
			int o = q * cov;
			int dy = y * 16 + 8 - hz;
			if (cov < 16 && dy > 40) { // the floor, chequered
				int rd = (D_WALL * 8 * 256) / dy; // Q8
				int fx = px + (rd * rx >> 14), fy = py + (rd * ry >> 14);
				if (((fx ^ fy) >> 7) & 1)
					o += (dy > 68 ? 32 : 16) * (16 - cov);
			}
			out[y * FX_W + x] = (o + 128) >> 8;
		}
	}
	const uint8_t *im = img(st[1] + 2, &w, &h);
	for (int k = 0; k < ne; k++, e += 7) {
		int t0i = e[4] * 100, tf = e[5] * 100, td = e[6] * 100, fr;
		if ((int)t < t0i)
			continue;
		int m = (int)t < td ? (((int)t - t0i) << 8) / (td - t0i) : 256;
		int ex = e[0] * 16 + ((e[2] - e[0]) * m >> 4), ey = e[1] * 16 + ((e[3] - e[1]) * m >> 4);
		int age = (int)t - td;
		fr = age < 0 ? (t >> 8) & 1 : age < 260 ? 2 : 3;
		for (int pass = 0; pass < 2; pass++) {
			if (pass) { // its ball of fire comes flying
				int q = (int)t - tf;
				if (!e[5] || q < 0 || q > 600)
					break;
				ex += (px - ex) * q / 760;
				ey += (py - ey) * q / 760;
			}
			int dx = ex - px, dy = ey - py;
			int z = (dx * c + dy * sn) >> 12, sd = (-dx * sn + dy * c) >> 12; // Q10
			if (z < 300)
				continue;
			int mid = FX_W * 8 + sd * (D_FOC * 16) / z;
			int size = (D_WALL * 15 << 10) / z;
			int foot = hz + ((D_WALL * 8) << 10) / z;
			if (!pass) {
				doom_sprite(im, w, h, fr, mid - size / 2, foot - size, size, 16, z, zb, out);
				continue;
			}
			int rr = (D_WALL * 2 << 10) / z + 8; // radius
			for (int y = 0; y < FX_H; y++)
				for (int x = 0; x < FX_W; x++) {
					int qx = x * 16 + 8 - mid, qy = y * 16 + 8 - hz, d2 = qx * qx + qy * qy;
					if (z < zb[x] && d2 < rr * rr)
						out[y * FX_W + x] = d2 * 3 < rr * rr || (rnd_next() & 1) ? 15 : 5;
				}
		}
	}
	// the gun: it kicks, and is pumped after a shot
	im = img(st[1] + 3, &w, &h);
	int gx = (FX_W - w) / 2 + (bob >> 13), gy = FX_H - h + (walk && bob > 0) + (flash ? 1 : shot > 350 && shot < 700 ? 2 : 0);
	if (flash)
		for (int y = 0; y < 7; y++)
			for (int x = -6; x <= 6; x++) {
				int ab = x < 0 ? -x : x, v = y - 3 < 0 ? 3 - y : y - 3, yy = gy - 5 + y;
				if (yy >= 0 && yy < FX_H && (ab + v < 4 || ab == v || (!v && ab < 7)))
					out[yy * FX_W + FX_W / 2 + x] = 15;
			}
	for (int y = 0; y < h && gy + y < FX_H; y++)
		for (int x = 0; x < w; x++) {
			int q = pix(im, w, x, y);
			if (q)
				out[(gy + y) * FX_W + gx + x] = q > 1 ? q : 0;
		}
	/* the screen before melts away: every column slides down, each begins
	 * at its own moment */
	if (st[19] && t < 1500) {
		im = img(st[19] - 1, &w, &h);
		int wait = 200;
		for (int x = 0; x < FX_W; x++) {
			uint32_t r = hash32(x / 2 + 77);
			wait += (int)(r % 3 - 1) * 90;
			wait = wait < 0 ? 0 : wait > 500 ? 500 : wait;
			int off = ((int)t - 100 - wait) * FX_H / 640;
			off = off < 0 ? 0 : off;
			for (int y = off; y < FX_H; y++)
				out[y * FX_W + x] = pix(im, w, x, y - off);
		}
	}
}

#ifdef __riscv
#pragma GCC pop_options
#endif

#define BLOBS (7)
/* Liquid metal: n drops at bx, by (1/8 LED from the middle), rec = 2^20 /
 * (reach squared). Each adds a hump to a common height; where that rises
 * above thr (Q12) there is metal, so drops that come close flow together.
 * The surface is lit from the upper left, with a weak light from below.
 * set (0..256): the metal gathers in the picture d; gleam: a dark band
 * that runs across it, column of its middle. */
FX_OVL(7)
static void chrome_points(const int16_t *bx, const int16_t *by, const int16_t *rec, int n, int thr,
		int level, int set, int gleam, const uint8_t *d, int w, int h, uint8_t *out)
{
	int ox = (FX_W - w) >> 1, oy = (mh - h) >> 1;
	for (int y = 0; y < FX_H; y++) {
		int py = (2 * y + 1 - mh) * 4;
		for (int x = 0; x < FX_W; x++) {
			int px = (2 * x + 1 - FX_W) * 4, f = 0, gx = 0, gy = 0, l = 0;
			for (int i = 0; i < n; i++) {
				int dx = px - bx[i], dy = py - by[i];
				int u = 4096 - (((dx * dx + dy * dy) >> 2) * rec[i] >> 6);
				if (u <= 0)
					continue;
				f += u * u >> 12;
				int k = u * rec[i] >> 10;
				gx += dx * k;
				gy += dy * k;
			}
			int e = f - thr;
			if (e > 0) {
				gx >>= 9;
				gy >>= 9;
				gx = gx > 180 ? 180 : gx < -180 ? -180 : gx;
				gy = gy > 180 ? 180 : gy < -180 ? -180 : gy;
				int m = root(gx * gx + gy * gy);
				int s = 256 - (e >> 4); // slope: 256 at the edge, 0 on top
				if (s < 0)
					s = 0;
				if (!m)
					m = 1;
				// how far the surface faces the light, 256 = straight at it
				int c = (-(gx * 5 + gy * 6) * s / m) / 10 + ((70 * (65536 - s * s)) >> 16);
				if (c > 0) {
					c += c >> 1;
					if (c > 256)
						c = 256;
					l = 1 + ((c * c >> 8) * c * 14 >> 16);
				} else {
					l = c < -120 ? 6 : 1;
				}
				if (e < 160) // soft edge
					l = (l * e + 159) / 160;
				l = l * level / 15;
			}
			if (set) {
				int ix = x - ox, iy = y - oy;
				int q = (ix >= 0 && ix < w && iy >= 0 && iy < h) ? pix(d, w, ix, iy) : 0;
				l = l * (256 - set) >> 8;
				if (q && (f >> 4) + set * 2 > 256) { // the metal stays where the picture is
					int g = x + (y >> 1) - gleam;
					l = g >= -1 && g <= 1 ? 3 : q;
				}
			}
			out[y * FX_W + x] = l;
		}
	}
}

/* Every lit pixel of the picture flies off on its own straight line and
 * fades; where each one goes follows from its number and the seed alone. */
static void burst(const uint8_t *d, int w, int h, uint32_t t, uint32_t dur, uint8_t *out)
{
	int ox = (FX_W - w) / 2, oy = (mh - h) >> 1;

	memset(out, 0, FX_W * FX_H);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int l = pix(d, w, x, y);
			if (!l)
				continue;
			uint32_t hsh = hash32(burst_seed + y * w + x);
			int a = hsh & 1023;
			int speed = 5 + ((hsh >> 10) & 31);              // LEDs a second
			uint32_t life = dur / 2 + ((hsh >> 15) % (dur / 2 + 1));
			if (t >= life)
				continue;
			// a short glow before they leave
			uint32_t fly = t > 120 ? t - 120 : 0;
			int32_t dist = (int32_t)(speed * fly) * 66;      // Q16 LEDs: 65536 / 1000
			// half speed up and down: the display is only 11 LEDs high
			int nx = ox + x + (int)(((((int64_t)dist * fx_cos(a)) >> 14) + 0x8000) >> 16);
			int ny = oy + y + (int)(((((int64_t)dist * fx_sin(a)) >> 15) + 0x8000) >> 16);
			if (nx < 0 || nx >= FX_W || ny < 0 || ny >= FX_H)
				continue;
			int b = l - (int)(l * t / life);
			if (b < 1)
				b = 1;
			if (out[ny * FX_W + nx] < b)
				out[ny * FX_W + nx] = b;
		}
	}
}

static void plot(uint8_t *out, int x, int y, int l)
{
	if ((unsigned)x < FX_W && (unsigned)y < FX_H && out[y * FX_W + x] < l)
		out[y * FX_W + x] = l;
}

/* A line between two points given in 1/16 LED, with the light l. Where it
 * runs between two LEDs both get their share, so it has no steps. */
static void line(uint8_t *out, int x0, int y0, int x1, int y1, int l)
{
	x0 -= 8, y0 -= 8, x1 -= 8, y1 -= 8; // the LEDs' middles at whole numbers
	int dx = x1 - x0, dy = y1 - y0, t;
	int steep = (dy < 0 ? -dy : dy) > (dx < 0 ? -dx : dx);
	if (steep) {
		t = x0, x0 = y0, y0 = t;
		t = x1, x1 = y1, y1 = t;
	}
	if (x0 > x1) {
		t = x0, x0 = x1, x1 = t;
		t = y0, y0 = y1, y1 = t;
	}
	dx = x1 - x0;
	int grad = dx ? ((y1 - y0) << 12) / dx : 0;
	for (int x = (x0 + 8) >> 4; x <= (x1 + 8) >> 4; x++) {
		int y = y0 + (((x * 16 - x0) * grad) >> 12);
		int yi = y >> 4, f = y & 15;
		int a = (l * (16 - f) + 8) >> 4, b = (l * f + 8) >> 4;
		if (steep) {
			plot(out, yi, x, a);
			plot(out, yi + 1, x, b);
		} else {
			plot(out, x, yi, a);
			plot(out, x, yi + 1, b);
		}
	}
}

/* A cube of wire, half an edge h (1/16 LED) long, turned by ax, ay, az
 * about the three axes, its middle cx to the right of the display's.
 * Seen from 6 h away, so the near side is larger than the far side; near
 * edges are brighter than far ones. */
static void cube(uint8_t *out, int cx, int ax, int ay, int az, int h, int level)
{
	int px[8], py[8], pz[8];
	int sa = fx_sin(ax), ca = fx_cos(ax), sb = fx_sin(ay), cb = fx_cos(ay);
	int sg = fx_sin(az), cg = fx_cos(az);

	for (int v = 0; v < 8; v++) {
		int x = (v & 1) ? h : -h, y = (v & 2) ? h : -h, z = (v & 4) ? h : -h, t;
		t = (y * ca - z * sa) >> 14; z = (y * sa + z * ca) >> 14; y = t; // about x
		t = (x * cb + z * sb) >> 14; z = (z * cb - x * sb) >> 14; x = t; // about y
		t = (x * cg - y * sg) >> 14; y = (x * sg + y * cg) >> 14; x = t; // about z
		int k = (6 * h << 10) / (6 * h + z); // nearer is larger
		px[v] = FX_W * 8 + cx + ((x * k) >> 10);
		py[v] = mh * 8 + ((y * k) >> 10);
		pz[v] = z;
	}
	for (int a = 0; a < 8; a++) {
		for (int bit = 1; bit < 8; bit <<= 1) {
			int b = a ^ bit;
			if (a > b)
				continue;
			// the edge's middle is between -1.5 h (near) and 1.5 h (far)
			int zm = (pz[a] + pz[b]) / 2 + 3 * h / 2;
			int l = level - (level * 5 * zm) / (24 * h); // far: 3/8 of the light
			line(out, px[a], py[a], px[b], py[b], l < 2 ? 2 : l > level ? level : l);
		}
	}
}

/* Like a bad signal on a picture tube: for a moment some rows jump
 * sideways, a pair tears, one goes weak or turns to noise, the picture
 * slips a line. Short bursts, clean picture in between. */
static void glitch(int strength, uint32_t now, uint8_t *out)
{
	if (now >= g_until) {
		if (g_burst_left) {
			g_burst_left--;
			g_active = 1;
			g_until = now + 50 + rnd_next() % 50;
			memset(g_shift, 0, sizeof(g_shift));
			memset(g_dim, 0, sizeof(g_dim));
			int k = 1 + rnd_next() % strength;
			for (int b = 0; b < k; b++) {
				int top = rnd_next() % FX_H;
				int dx = 2 + rnd_next() % (2 + 2 * k);
				if (rnd_next() & 1)
					dx = -dx;
				g_shift[top] = dx;
				if (top + 1 < FX_H && (rnd_next() & 1))
					g_shift[top + 1] = dx;
			}
			for (int y = 0; y < FX_H; y++) {
				if ((int)(rnd_next() % 100) < 4 * k)
					g_shift[y] += (int)(rnd_next() & 2) - 1;
				if ((int)(rnd_next() % 100) < 5 * k)
					g_dim[y] = 1 + (rnd_next() & 1);
			}
			g_noise = k >= 2 ? (int)(rnd_next() % FX_H) : -1;
			g_roll = (k == 3 && (rnd_next() & 1)) ? (int)(rnd_next() & 2) - 1 : 0;
		} else if (g_active) { // clean again for a while
			g_active = 0;
			g_until = now + 120 + rnd_next() % 280;
		} else {
			g_burst_left = 2 + rnd_next() % 3;
		}
	}
	if (!g_active)
		return;

	/* in place, to save RAM: rows are done in the order in which each one's
	 * source row is still untouched; the row that wraps around is kept */
	static uint8_t row[FX_W], wrap[FX_W];
	int up = g_roll >= 0; // source is the same row or the one below: go downwards
	memcpy(wrap, out + (up ? 0 : FX_H - 1) * FX_W, FX_W);
	for (int k = 0; k < FX_H; k++) {
		int y = up ? k : FX_H - 1 - k;
		int sy = y + g_roll;
		const uint8_t *s = (sy < 0 || sy >= FX_H) ? wrap : out + sy * FX_W;
		for (int x = 0; x < FX_W; x++) {
			int sx = x - g_shift[y];
			int v = (sx >= 0 && sx < FX_W) ? s[sx] : 0;
			if (y == g_noise) {
				uint32_t r = rnd_next() % 5;
				v = r < 2 ? 0 : r == 2 ? 3 : r == 3 ? 8 : 15;
			}
			row[x] = v >> g_dim[y];
		}
		memcpy(out + y * FX_W, row, FX_W);
	}
}

#ifdef FX_SOLID
#include "fx_solid.h"
#include "fx_more.h"

#ifdef __riscv
/* from the linker file: where each group lies in the flash */
extern const uint32_t _ovl0_lma[], _ovl1_lma[], _ovl2_lma[], _ovl3_lma[], _ovl4_lma[], _ovl5_lma[],
		_ovl6_lma[], _ovl7_lma[], _ovl8_lma[], _ovl_end_lma[];
extern uint32_t _ovl_vma[];
static void need_code(int kind)
{
	static const uint8_t group[K_LAST + 1] = {
		[K_DARK] = 255, [K_VIEW] = 0, [K_BURST] = 255, [K_MOIRE] = 1, [K_PLASMA] = 1, [K_TUNNEL] = 1,
		[K_CUBES] = 255, [K_WAVE] = 1, [K_HINGE] = 0, [K_SINE] = 0, [K_FIRE] = 7, [K_CHROME] = 7, [K_DOOM] = 255,
		[K_TUBE] = 2, [K_COLUMN] = 8, [K_DICE] = 2, [K_LETTERS] = 8, [K_CLOTH] = 8, [K_BALLS] = 8,
		[K_WATER] = 3, [K_PIPE] = 3, [K_SATURN] = 3, [K_BOING] = 4, [K_CRADLE] = 4,
		[K_HILLS] = 5, [K_STARS] = 5, [K_BLAZE] = 5, [K_WAX] = 6, [K_NOVA] = 6 };
	static const uint32_t *const lma[] = { _ovl0_lma, _ovl1_lma, _ovl2_lma, _ovl3_lma, _ovl4_lma, _ovl5_lma,
		_ovl6_lma, _ovl7_lma, _ovl8_lma, _ovl_end_lma };
	static uint8_t in = 255;
	int g = group[kind];
	if (g == 255 || g == in)
		return;
	uint32_t *to = _ovl_vma;
	for (const uint32_t *p = lma[g]; p < lma[g + 1]; p++)
		*to++ = *p;
	__asm__ volatile("fence.i");
	in = g;
}
#else
static void need_code(int kind) { (void)kind; }
#endif
#endif

/* In a function of its own, so that its tables are not on the stack while
 * solid() needs 4 KB there. */
static __attribute__((noinline)) void flat_step(const uint8_t *st, uint32_t t, uint32_t dur, uint32_t now, uint8_t *out)
{
	int w, h;
	const uint8_t *d = img(st[1], &w, &h);

	if (st[0] == K_BURST) {
		burst(d, w, h, t, dur, out);
	} else if (st[0] == K_VIEW) {
		int u = (int)((t << 12) / dur); // 0..4095
		int ls = rd16(st + 4) + (((rd16(st + 6) - rd16(st + 4)) * u) >> 12);
		int ang = rd16(st + 8) + (((rd16(st + 10) - rd16(st + 8)) * u) >> 12);
		int px = 0, py = 0;
		if (st[14]) {
			int lap = (u * st[14]) >> 2; // 1/1024 turns along the figure 8
			px = -((st[12] * fx_cos(lap)) >> 14);
			py = (st[13] * fx_sin(2 * lap)) >> 14;
			ang += (st[16] * 4 * fx_cos(2 * lap)) >> 14;
		}
		if (st[15] & F_PAN) {
			/* from (st[12], st[13]) half pixels off the picture's middle
			 * (signed) to the middle, in step with the width of what is
			 * seen, so the starting point stays in sight while zooming out */
			int32_t e0 = fx_exp2(-rd16(st + 4)) >> 4, e1 = fx_exp2(-rd16(st + 6)) >> 4;
			int32_t num = e1 - (int32_t)(fx_exp2(-ls) >> 4), den = e1 - e0;
			while (den >= (1 << 18) || den <= -(1 << 18))
				den >>= 1, num >>= 1;
			int f = den ? (num << 12) / den : 0; // 4096 at the start, 0 at the end
			f = f < 0 ? 0 : f > 4096 ? 4096 : f;
			px = ((int8_t)st[12] * 2 * f) >> 12;
			py = ((int8_t)st[13] * 2 * f) >> 12;
		}
		if (st[15] & F_CROSS) // from st[12] quarter pixels left of the middle to as far right
			px = (st[12] * (2048 - u)) >> 11;
		view(d, w, h, ls, ang, px, py, st[18] ? st[18] : 16, st[15] & F_TILE, 0, out);
		if (st[15] & F_TWIN) // once more, turned (and flying) the other way, on top
			view(d, w, h, ls, -ang, (st[15] & F_CROSS) ? -px : px, py, st[18] ? st[18] : 16, st[15] & F_TILE, 1, out);
		if (st[17])
			glitch(st[17] > 3 ? 3 : st[17], now, out);
	}
	if (st[0] == K_MOIRE) {
		// the two middles run on different loops, st[14] times in this step
		int a = (int)(((uint64_t)t << 10) / dur) * (st[14] ? st[14] : 1);
		int c1x = FX_W + ((30 * fx_cos(a)) >> 14);
		int c1y = mh + ((14 * vh / FX_H * fx_sin(2 * a)) >> 14);
		int c2x = FX_W + ((34 * fx_cos(a + 400)) >> 14);
		int c2y = mh + ((12 * vh / FX_H * fx_sin(3 * a + 150)) >> 14);
		int wd = st[12] ? st[12] : 6;
		moire_points(c1x, c1y, c2x, c2y, 256 / wd, st[13] > 15 ? 15 : st[13], out);
	}
	if (st[0] == K_HINGE) {
		/* the picture swings like a door about the upright line through
		 * its middle: first its left side comes towards the viewer,
		 * then its right side, st[14] times; what is nearer is larger
		 * and brighter */
		int16_t us[2 * FX_W], ks[2 * FX_W];
		uint8_t sh[FX_W];
		int amax = st[12] ? st[12] : 142, dq = (st[13] ? st[13] : 60) * 4; // viewer's distance, quarter LEDs
		int zq = st[16] ? st[16] : 48, gain = st[18] ? st[18] : 16;
		int th = (amax * fx_sin((int)((t * 1024 * (st[14] ? st[14] : 2)) / dur))) >> 14;
		int sn = fx_sin(th), cs = fx_cos(th);
		if (st[17]) { // lying down: first the top comes towards the viewer, then the bottom
			for (int sy = 0; sy < 2 * FX_H; sy++) {
				int ys = 2 * sy + 1 - 2 * mh;
				int den = (dq * cs - ys * sn) >> 6;
				us[sy] = -1;
				ks[sy] = 0;
				int k = 256;
				if (den > 0) {
					int v = (ys * dq * 256) / den;
					k = ((dq + ((v * sn) >> 14)) * 256) / dq;
					int pv = h * 8 + (v * 256) / zq;
					if (v > -2000 && v < 2000 && pv >= 0 && pv < 32000 && k > 0 && k < 2048) {
						us[sy] = pv;
						ks[sy] = (k * 64) / zq;
					}
				}
				if (sy & 1) {
					int l = 13 - (((k - 256) * 24) >> 8);
					l = l < 3 ? 3 : l > 16 ? 16 : l;
					sh[sy >> 1] = (l * gain) >> 4;
				}
			}
			hinge_rows(d, w, h, us, ks, sh, out);
		} else {
		for (int sx = 0; sx < 2 * FX_W; sx++) {
			int xs = 2 * sx + 1 - 2 * FX_W; // quarter LEDs from the middle
			int den = (dq * cs - xs * sn) >> 6; // Q8
			us[sx] = -1;
			ks[sx] = 0;
			int k = 256;
			if (den > 0) {
				int u = (xs * dq * 256) / den; // on the door, quarter LEDs
				k = ((dq + ((u * sn) >> 14)) * 256) / dq; // 256 at the hinge, less when nearer
				int pu = w * 8 + (u * 256) / zq;
				if (u > -2000 && u < 2000 && pu >= 0 && pu < 32000 && k > 0) {
					us[sx] = pu;
					ks[sx] = (k * 64) / zq;
				}
			}
			if (sx & 1) {
				int l = 13 - (((k - 256) * 24) >> 8);
				l = l < 3 ? 3 : l > 16 ? 16 : l;
				sh[sx >> 1] = (l * gain) >> 4;
			}
		}
		hinge_points(d, w, h, us, ks, 0, sh, out);
		}
	}
	if (st[0] == K_SINE) {
		/* the picture (a line of text) runs through from right to left
		 * during the step, riding on a wave that runs along the display */
		int16_t us[2 * FX_W], ks[2 * FX_W], vs[2 * FX_W];
		uint8_t sh[FX_W];
		int zq = st[16] ? st[16] : 45, gain = st[18] ? st[18] : 16;
		int amp = st[12], wl = st[13] ? st[13] : 22, sp = st[14] ? st[14] : 8;
		// way to go, 1/16 LED: the display's width and the picture's
		int32_t p = (int32_t)(((uint64_t)t * (FX_W * 16 + (w * 16 * zq >> 6) + 16)) / dur);
		int astep = (1024 << 8) / (wl * 4), a0 = (int)(t * sp >> 3);
		for (int sx = 0; sx < 2 * FX_W; sx++) {
			// 1/16 LED from the picture's left edge, then 1/16 pixel
			int32_t u = ((2 * sx + 1) * 4 - (FX_W * 16 - p)) * 64 / zq;
			us[sx] = u < 0 || u > 32000 ? -1 : u;
			ks[sx] = 16384 / zq;
			int off = (amp * fx_sin(a0 + (((2 * sx + 1) * astep) >> 8))) >> 14; // 1/16 LED upwards
			vs[sx] = h * 128 + off * 1024 / zq;
			sh[sx >> 1] = gain;
		}
		hinge_points(d, w, h, us, ks, vs, sh, out);
	}
	if (st[0] == K_WAVE) {
		int cell = st[12] ? st[12] : 8, sp = st[14] ? st[14] : 8;
		wave_points(256 / cell, st[16], (int)(t * sp >> 3), (int)(t * sp >> 9),
				st[13] > 15 ? 15 : st[13], out);
	}
	if (st[0] == K_FIRE)
		fire_points(t0 % 100000 + t, st[12] ? st[12] : 30, st[14] ? st[14] : 8,
				st[13] > 15 ? 15 : st[13], out);
	if (st[0] == K_DOOM)
		doom(st, t, out);
	if (st[0] == K_CHROME) {
		int16_t bx[BLOBS], by[BLOBS], rec[BLOBS];
		int n = st[12] ? st[12] : 6, w = 0, h = 0, set = 0, gleam = -99;
		if (n > BLOBS)
			n = BLOBS;
		uint32_t on = st[4] | (st[5] << 8), off = st[6] | (st[7] << 8);
		int a = (int)(t * (st[14] ? st[14] : 8) >> 6); // 1/1024 turns
		const uint8_t *d = 0;
		if (st[19]) {
			d = img(st[19] - 1, &w, &h);
			if (t >= on && t < off + 1024) { // it sets within a second and melts within one
				set = t < off ? (int)((t - on) >> 2) : 256 - (int)((t - off) >> 2);
				set = set > 256 ? 256 : set < 0 ? 0 : set;
				if (t > on + 1600 && t < off)
					gleam = (int)((t - on - 1600) % 2600 / 28) - 4;
			}
		}
		for (int i = 0; i < n; i++) {
			// each drop has its own way to and fro, and swells and shrinks a little
			bx[i] = (int16_t)((168 * fx_sin(a * (3 + i % 3) / 4 + i * 390)) >> 14);
			by[i] = (int16_t)(((i & 1 ? 26 : 34) * vh / FX_H * fx_cos(a * (5 + i % 4) / 4 + i * 230)) >> 14);
			int rr = 52 + (i * 5) % 17 + ((6 * fx_sin(a * 2 + i * 300)) >> 14);
			rec[i] = (int16_t)((1 << 20) / (rr * rr));
		}
		// at the start the metal wells up out of nothing
		int thr = 1300 + (t < 700 ? (int)(700 - t) * 4 : 0) + set * 6;
		chrome_points(bx, by, rec, n, thr, st[13] > 15 ? 15 : st[13], set, gleam, d, w, h, out);
	}
	if (st[0] == K_CUBES) {
		/* two cubes fly at each other, meet in the middle and bounce
		 * back, st[14] times; each turns its own way */
		int h = st[12] ? st[12] : 38, level = st[13] > 15 ? 15 : st[13];
		int n = st[14] ? st[14] : 4, sp = st[16] ? st[16] : 8;
		int c = fx_cos((int)(((uint64_t)t * 512 * n) / dur)); // one half turn per bounce
		if (c < 0)
			c = -c;
		// at the meeting their corners just pass into each other
		int three = st[17] == 3; // a third cube stands in the middle and is hit from both sides
		int near = three ? 2 * h : h, far = FX_W * 8 - 2 * h;
		int cx = near + (((far - near) * c) >> 14);
		int a = (int)(t * sp >> 5); // 1/1024 turns: a quarter turn a second at sp = 8
		if (st[17] == 4) {
			/* four in a row, passing the push on like the balls of a
			 * cradle: the inner two meet in the middle, fly back and
			 * hit the outer two, which fly out (half out of the
			 * display), come back and hit the inner two again. All at
			 * one speed; st[14] rounds. */
			int rin = 3 * h, din = 2 * h, rout = 5 * h, dout = FX_W * 8 - rout;
			if (dout < h)
				dout = h;
			int total = 2 * (din + dout);
			int u = (int)(((uint32_t)t * n * total / dur) % total); // below 2^31: t < 65536, n <= 40, total < 704
			int ci = rin, co = rout;
			if (u < din)
				ci = rin - u;
			else if (u < 2 * din)
				ci = h + u - din;
			else if (u < 2 * din + dout)
				co = rout + u - 2 * din;
			else
				co = rout + total - u;
			cube(out, -co, 500 + a * 5 / 4, 200 - a * 2, a, h, level);
			cube(out, co, 700 - a * 3 / 2, a * 5 / 4, 350 - a, h, level);
			cx = ci;
		}
		cube(out, -cx, a * 3 / 2, a * 2, a / 2, h, level);
		cube(out, cx, 300 - a * 2, 100 - a * 3 / 2, a * 2 / 3, h, level);
		if (three) {
			// it swells for a moment when it is hit
			int hit = c < 4096 ? 4096 - c : 0; // 0..4096
			cube(out, 0, 150 + a, 400 - a * 5 / 4, -a, h + ((h * hit) >> 14), level);
		}
	}
	if (st[0] == K_TUNNEL) {
		int16_t ls[8], lc[8];
		uint32_t thr[TUNNEL_RINGS];
		uint8_t lev[TUNNEL_RINGS + 1];
		int16_t ox[TUNNEL_RINGS], oy[TUNNEL_RINGS];
		int nl = st[12] ? (st[12] > 8 ? 8 : st[12]) : 6;
		int level = st[13] > 15 ? 15 : st[13];
		int sp = st[14] ? st[14] : 8, tw = (int8_t)st[16];
		int rot = (int)((int32_t)t * tw >> 7); // the walls turn
		for (int l = 0; l < nl; l++) {
			ls[l] = fx_sin(rot + l * 512 / nl);
			lc[l] = fx_cos(rot + l * 512 / nl);
		}
		// the far end wanders in a lying figure 8, st[17] times
		int a = (int)(((uint64_t)t << 10) / dur) * (st[17] ? st[17] : 1);
		int fx = 2 * FX_W + ((56 * fx_cos(a)) >> 14), fy = 2 * mh + ((12 * vh / FX_H * fx_sin(2 * a)) >> 14);
		/* each ring is wider than the one inside it by the same factor,
		 * chosen so that the squares are as deep as they are wide:
		 * log2(factor) * 256 = 1160 / nl. They move outwards: flying in. */
		int step = 1160 / nl;
		int full = (st[18] ? st[18] : 16) * 2; // quarter LEDs
		uint32_t ph = t * sp >> 4; // 256 = one ring
		int nr = 0;
		for (; nr < TUNNEL_RINGS; nr++) {
			int lg = (int)(((nr * 256 + (ph & 255)) * step) >> 8); // log2(radius) * 256
			if (lg >= 7 * 256 + 200) // beyond the display from anywhere on it
				break;
			uint32_t r = fx_exp2(lg) >> 16; // quarter LEDs
			thr[nr] = fx_exp2(2 * lg) >> 16;
			// darker the further in: full light only st[18] half LEDs out
			// st[1] = 2: with the square of the distance, so the middle is
			// darker and the light rises faster towards the outside
			// st[1] = 3: with its cube, steeper still
			lev[nr] = (int)r >= full ? level :
					st[1] == 3 ? (int)(r * r * r * level) / (full * full * full) :
					st[1] == 2 ? (int)(r * r * level) / (full * full) : (int)(r * level) / full;
			/* a ring's middle: at the far end while it is small, at the
			 * display's middle once it is 24 LEDs across (lg = 6.5 * 256);
			 * in between along a curve that leaves the far end gently */
			int k = lg >= 1664 ? 256 : (lg * lg) / 10816; // 0..256
			ox[nr] = fx + (((2 * FX_W - fx) * k) >> 8);
			oy[nr] = fy + (((2 * mh - fy) * k) >> 8);
		}
		lev[nr] = level;
		tunnel_points(fx, fy, ox, oy, thr, lev, nr, ph >> 8, ls, lc, nl, out);
	}
	if (st[0] == K_PLASMA) {
		int sp = st[14] ? st[14] : 8; // speed, 8 = normal
		int32_t ph[4] = { (int32_t)(t * sp >> 5), -(int32_t)(t * sp * 3 >> 7),
				(int32_t)(t * sp * 5 >> 8), -(int32_t)(t * sp * 7 >> 8) };
		int a = (int)(t * sp >> 6);
		plasma_points(ph, st[12] ? st[12] : 8, FX_W + ((36 * fx_cos(a)) >> 14),
				mh + ((16 * vh / FX_H * fx_sin(a + a / 2)) >> 14), st[13] > 15 ? 15 : st[13], out);
	}
	if (st[19] && (st[15] & F_SCROLL) && (st[0] == K_PLASMA || st[0] == K_MOIRE || st[0] == K_TUNNEL || st[0] == K_WAVE)) {
		/* the top picture runs through from right to left, in steps of
		 * 1/16 LED: after "wait" ms its first column enters on the right,
		 * "tail" ms before the end its last one has left on the left */
		int ow, oh;
		const uint8_t *o = img(st[19] - 1, &ow, &oh);
		uint32_t wait = st[4] | (st[5] << 8), tail = st[6] | (st[7] << 8);
		if (wait + tail < dur && t >= wait && t < dur - tail) {
			// 16ths of an LED between the picture's left edge and the display's
			int32_t pos = (int32_t)(((uint64_t)(t - wait) * (ow + FX_W) * 16) / (dur - wait - tail))
					- FX_W * 16;
			if (st[15] & F_SHARP)
				pos &= ~15;
			int f = pos & 15, first = pos >> 4; // picture column under display column 0
			int oy = (mh - oh) >> 1;
			for (int y = 0; y < oh; y++) {
				if (y + oy < 0 || y + oy >= FX_H)
					continue;
				uint8_t *q = out + (y + oy) * FX_W;
				for (int x = 0; x < FX_W; x++) {
					int c = first + x;
					int p0 = (c >= 0 && c < ow) ? pix(o, ow, c, y) : 0;
					int p1 = (c + 1 >= 0 && c + 1 < ow) ? pix(o, ow, c + 1, y) : 0;
					if (!p0 && !p1)
						continue; // nothing of the picture here
					// where the picture is empty the background counts
					q[x] = ((p0 ? p0 : q[x]) * (16 - f) + (p1 ? p1 : q[x]) * f + 8) >> 4;
				}
			}
		}
	} else
	if (st[19] && st[0] != K_DARK && st[0] < K_CHROME) {
		/* a second picture on top, still and in the middle: its lit
		 * pixels replace what is underneath */
		int ow, oh;
		const uint8_t *o = img(st[19] - 1, &ow, &oh);
		int ox = (FX_W - ow) / 2, oy = (mh - oh) >> 1;
		for (int y = 0; y < oh; y++) {
			if (y + oy < 0 || y + oy >= FX_H)
				continue;
			for (int x = 0; x < ow; x++) {
				int l = pix(o, ow, x, y);
				if (!l || x + ox < 0 || x + ox >= FX_W)
					continue;
				uint8_t *q = out + (y + oy) * FX_W + x + ox;
				/* "through": a lit pixel of the top picture loses part of
				 * its light where the step left the LED dark, so the
				 * pattern underneath runs on across the picture */
				if ((st[15] & F_THROUGH) && l > 1 && !*q)
					l = l > 8 ? l - 6 : 2;
				*q = l;
			}
		}
	}
}

void fx_frame(uint32_t now, uint8_t *out)
{
	memset(out, 0, FX_W * FX_H);
	fx_fine = 0;
	if (!sc)
		return;
	if (walled && started && (int32_t)(now - t0) < 0)
		started = 0; // the wall's clock was set back
	if (!started) {
		started = 1;
		cur = 0;
		t0 = now;
		if (walled) { // all badges are at the same place of the scene
			uint32_t all = 0;
			for (int i = 0; i < nsteps; i++) {
				const uint8_t *s = sc + 4 + nimg * 4 + i * STEP_SIZE;
				all += s[2] | (s[3] << 8);
			}
			t0 = now - now % all;
		}
		burst_seed = rnd_next();
		g_until = 0;
		g_active = 0;
		g_burst_left = 0;
	}
	int loop = sc[3] ? sc[3] : nsteps; // the steps behind these belong to a poke
	if (poked) {
		poked = 0;
		if (sc[3] && !walled) {
			if (cur < loop)
				back_to = cur;
			cur = loop;
			t0 = now;
		} else if (!walled) { // no steps for a poke: on to the next step
			cur = cur + 1 < nsteps ? cur + 1 : 0;
			t0 = now;
		}
	}
	const uint8_t *st;
	uint32_t dur;
	for (int rounds = 0;; rounds++) { // the step that "now" falls in
		if (rounds > 600) { // broken, or far behind: begin again
			started = 0;
			return;
		}
		st = sc + 4 + nimg * 4 + cur * STEP_SIZE;
		dur = st[2] | (st[3] << 8);
		if (now - t0 < dur)
			break;
		if (walled && now - t0 > 600000) { // set far ahead: no need to run through it all
			started = 0;
			return;
		}
		t0 += dur;
		if (++cur >= nsteps && loop < nsteps)
			cur = back_to; // the poke is over
		else if (cur == loop || cur >= nsteps)
			cur = 0;
		burst_seed = rnd_next();
		g_until = 0;
		g_active = 0;
		g_burst_left = 0;
	}
	uint32_t t = now - t0;
	if (walled) // chance must fall the same way everywhere
		burst_seed = hash32(t0 + cur);
#ifdef FX_SOLID
	need_code(st[0]);
	if (st[0] >= K_TUBE) {
		solid(st, t, dur, out);
		return;
	}
#endif
	flat_step(st, t, dur, now, out);
}
