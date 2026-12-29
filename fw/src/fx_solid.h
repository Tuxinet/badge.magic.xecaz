/* Solid things with real light on them, worked out live: every point of a
 * surface gets its own light from the way it faces. Part of fx.c. Lengths
 * are in 1/16 LED, x to the right, y down, z towards the viewer; directions
 * are in 1/256; light is 0..255. */

typedef uint32_t __attribute__((may_alias)) word_t;

static inline __attribute__((always_inline)) int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Light here is how bright it looks to the eye, 0..255; the display's driver
 * turns that into the time an LED is lit (fine_lut in main.c). */
static inline __attribute__((always_inline)) uint8_t put_light(int l) { return clampi(l, 0, 255); }

// whole root of v < 2^20
static inline __attribute__((always_inline)) int root20(uint32_t v)
{
	uint32_t r = 0, b = v < 1 << 14 ? 1 << 12 : 1 << 18;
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

FX_RAM2
static int ease(int f) { return (f * f >> 8) * (768 - 2 * f) >> 8; } // 0..256, soft at both ends

/* d: how straight a surface faces the lamp (256: fully), s: how straight the
 * direction in which it mirrors it, b: the same for the weak lamp behind. */
static inline __attribute__((always_inline)) int lit(int d, int s, int b)
{
	int l = 22;
	if (d > 0)
		l += (d * d * 50 >> 16) + (d * 80 >> 8);
	/* all together stay below 255: what is cut off there loses its shape */
	if (s > 196)
		l += (s - 196) * (s - 196) * 29 >> 10;
	if (b > 90)
		l += (b - 90) >> 2;
	return l;
}

/* What a surface that faces (nx, ny, nz) sends to the viewer: a lamp up on
 * the left in front, a weak one behind on the right for the shadow side's
 * edge, and a shine where it mirrors the lamp. */
static inline __attribute__((always_inline)) int lamp(int nx, int ny, int nz)
{
	return lit((nx * -118 + ny * -150 + nz * 170) >> 8, (nx * -65 + ny * -83 + nz * 233) >> 8,
			(nx * 200 + ny * 140 - nz * 70) >> 8);
}
// the same for a direction that is not 256 long
static inline __attribute__((always_inline)) int lamp_any(int nx, int ny, int nz)
{
	int inv = 65536 / (root20(nx * nx + ny * ny + nz * nz) + 1);
	return lamp(nx * inv >> 8, ny * inv >> 8, nz * inv >> 8);
}

/* ---- a tube along a curve ---- */
enum { C_DONUT, C_HELIX };
FX_OVL(2)
static void curve(int kind, int s, int t, int *p)
{
	if (kind == C_DONUT) { // three of them; tube() sets them side by side
		s = s * 3 & 1023;
		p[0] = 800 * fx_cos(s) >> 14, p[1] = 800 * fx_sin(s) >> 14, p[2] = 0;
	} else { // two strands; they join far outside the display
		int a = s < 512 ? s : 1023 - s;
		p[0] = (a - 256) * 25;
		a = a * 4 + (s < 512 ? 0 : 512);
		p[1] = 832 * fx_cos(a) >> 14;
		p[2] = 832 * fx_sin(a) >> 14;
	}
	(void)t;
}

/* n places along the curve, at each the half of the tube that can be seen.
 * Drawn twice as fine as the LEDs, nearest point first come. mix 0..256:
 * from the curve k0 to k1. */
#define TB (11)
FX_OVL(2)
static void tube(int k0, int k1, int mix, uint32_t t, const int16_t *m, int cx, int rad, int n, uint8_t *out)
{
	// distance and light in one: the larger is the nearer
	uint16_t zb[2 * FX_H * 2 * FX_W] __attribute__((aligned(4)));
	int p[2][3], q[3];
	int16_t sn[TB], cs[TB];
	for (word_t *z = (word_t *)zb; z < (word_t *)(zb + 2 * FX_H * 2 * FX_W); z++) {
		*z = 0;
		__asm__ volatile(""); // else it becomes a call of memset(), which runs byte by byte from the flash
	}
	for (int i = 0; i < TB; i++) {
		int a = (i * 2 - TB + 1) * 256 / TB;
		sn[i] = fx_sin(a) >> 6, cs[i] = fx_cos(a) >> 6;
	}
	for (int i = -2; i <= n; i++) {
		int s = (i * 1024 / n) & 1023;
		curve(k0, s, t, q);
		if (mix) {
			int q1[3];
			curve(k1, s, t, q1);
			for (int k = 0; k < 3; k++)
				q[k] += (q1[k] - q[k]) * mix >> 8;
		}
		int c[3];
		for (int k = 0; k < 3; k++)
			c[k] = (m[k * 3] * q[0] + m[k * 3 + 1] * q[1] + m[k * 3 + 2] * q[2]) >> 14;
		int one = s * 3 >> 10; // which donut
		int apart = k0 == C_DONUT ? 256 - mix : k1 == C_DONUT ? mix : 0;
		c[0] += (one - 1) * 3700 * apart >> 8;
		c[1] += ((one - 1) * apart * fx_sin((int)(t >> 1) + 256) >> 14) + ((one == 1) * apart * fx_sin((int)(t >> 1)) >> 14);
		if (i >= 0) {
			// the way the curve runs here
			int dx = c[0] - p[1][0], dy = c[1] - p[1][1], dz = c[2] - p[1][2];
			int jump = dx > 2800 || dx < -2800;
			int big = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) + (dz < 0 ? -dz : dz);
			while (big > 580)
				dx >>= 1, dy >>= 1, dz >>= 1, big >>= 1;
			int xy = root20(dx * dx + dy * dy), len = root20(dx * dx + dy * dy + dz * dz);
			int px = cx * 16 + p[0][0], py = mh * 128 + p[0][1];
			if (!jump && len && px > -800 && px < FX_W * 256 + 800) {
				// across: u lies in the picture's plane, v points at the viewer
				int ux = 256, uy = 0, vx, vy, vz;
				if (xy > 1)
					ux = dy * 256 / xy, uy = -dx * 256 / xy;
				dz = dz * 256 / len;
				vz = xy * 256 / len;
				vx = -uy * dz >> 8;
				vy = ux * dz >> 8;
				if (xy > 1)
					vx = -(dx * 256 / xy) * dz >> 8, vy = -(dy * 256 / xy) * dz >> 8;
				/* a point of the surface is u * sn + v * cs: everything
				 * that is needed of it is a sum of two such products */
				int du = (ux * -118 + uy * -150) >> 8, dv = (vx * -118 + vy * -150 + vz * 170) >> 8;
				int su = (ux * -65 + uy * -83) >> 8, sv = (vx * -65 + vy * -83 + vz * 233) >> 8;
				int bu = (ux * 200 + uy * 140) >> 8, bv = (vx * 200 + vy * 140 - vz * 70) >> 8;
				ux = ux * rad >> 4, uy = uy * rad >> 4, vx = vx * rad >> 4, vy = vy * rad >> 4, vz = vz * rad >> 8;
				int pz = (p[0][2] >> 4) + 128;
				for (int k = 0; k < TB; k++) {
					int a = sn[k], b = cs[k];
					int X = (px + ((ux * a + vx * b) >> 8)) >> 7, Y = (py + ((uy * a + vy * b) >> 8)) >> 7;
					if ((unsigned)X >= 2 * FX_W || (unsigned)Y >= 2 * FX_H)
						continue;
					int z = clampi(pz + (vz * b >> 8), 1, 255);
					uint16_t *o = &zb[Y * 2 * FX_W + X];
					if ((*o >> 8) >= z)
						continue;
					int l = lit((du * a + dv * b) >> 8, (su * a + sv * b) >> 8, (bu * a + bv * b) >> 8);
					l = l * (100 + (z * 156 >> 8)) >> 8; // what lies far back gets less
					*o = z << 8 | (l > 255 ? 255 : l < 1 ? 1 : l);
				}
			}
		}
		for (int k = 0; k < 3; k++)
			p[1][k] = p[0][k], p[0][k] = c[k];
	}
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			const uint16_t *o = &zb[y * 4 * FX_W + x * 2];
			int l = (o[0] & 255) + (o[1] & 255) + (o[2 * FX_W] & 255) + (o[2 * FX_W + 1] & 255);
			out[y * FX_W + x] = put_light(l >> 2);
		}
}

// a turn about x, then y, then z; Q14
static void turned(int ax, int ay, int az, int16_t *m)
{
	int sa = fx_sin(ax), ca = fx_cos(ax), sb = fx_sin(ay), cb = fx_cos(ay), sg = fx_sin(az), cg = fx_cos(az);
	int ss = sa * sb >> 14, cs = ca * sb >> 14;
	m[0] = cb * cg >> 14, m[1] = (ss * cg - ca * sg) >> 14, m[2] = (cs * cg + sa * sg) >> 14;
	m[3] = cb * sg >> 14, m[4] = (ss * sg + ca * cg) >> 14, m[5] = (cs * sg - sa * cg) >> 14;
	m[6] = -sb, m[7] = sa * cb >> 14, m[8] = ca * cb >> 14;
}

/* ---- dice ---- */
/* One die, half an edge h, its middle at (cx, cy). 2 x 2 points per LED: the
 * side a point sees is the one its line of sight meets first. */
FX_OVL(2)
static void die(const int16_t *m, int cx, int cy, int h, uint8_t *out)
{
	static FX_TAB uint16_t pips[7] = { 0, 0x010, 0x101, 0x111, 0x145, 0x155, 0x16d };
	static FX_TAB uint8_t face[6] = { 1, 2, 3, 6, 5, 4 };
	int inv[3], side[3], light[3];
	for (int i = 0; i < 3; i++) {
		int d = m[6 + i], sg = d < 0 ? -1 : 1; // how much this pair of sides faces us
		int ad = d * sg < 300 ? 300 : d * sg;
		inv[i] = (1 << 24) / ad; // Q10
		side[i] = face[i + (sg < 0 ? 3 : 0)];
		light[i] = lamp(m[i] * sg >> 6, m[3 + i] * sg >> 6, m[6 + i] * sg >> 6);
	}
	int r = h * 7 / 4 + 8, far = h * h * 3 + 200, m0 = m[0], m1 = m[1], m2 = m[2];
	int third = h / 3, step = h * 5 / 8;
	int x0 = clampi((cx - r) >> 4, 0, FX_W), x1 = clampi((cx + r + 15) >> 4, 0, FX_W);
	for (int y = 0; y < FX_H; y++) {
		int yy[2], r0[2], r1[2], r2[2];
		for (int k = 0; k < 2; k++) {
			int py = y * 16 + 4 + k * 8 - cy;
			yy[k] = far - py * py;
			r0[k] = m[3] * py, r1[k] = m[4] * py, r2[k] = m[5] * py;
		}
		if (yy[0] < 0 && yy[1] < 0)
			continue;
		for (int x = x0; x < x1; x++) {
			int sum = 0, hit = 0;
			for (int k = 0; k < 4; k++) {
				int px = x * 16 + 4 + (k & 1) * 8 - cx, j = k >> 1;
				if (px * px > yy[j])
					continue;
				int o[3] = { (m0 * px + r0[j]) >> 14, (m1 * px + r1[j]) >> 14, (m2 * px + r2[j]) >> 14 };
				int in = 1 << 28, ex = -(1 << 28), f = 0;
				for (int i = 0; i < 3; i++) {
					int s = m[6 + i] < 0 ? -o[i] : o[i];
					int a = (h - s) * inv[i], b = (-h - s) * inv[i];
					if (a < in)
						in = a, f = i;
					if (b > ex)
						ex = b;
				}
				if (in <= ex)
					continue;
				hit++;
				int z = in >> 10, u = f == 0 ? 1 : 0, v = f == 2 ? 1 : 2; // where on that side
				int a = o[u] + (m[6 + u] * z >> 14), b = o[v] + (m[6 + v] * z >> 14);
				int l = light[f];
				int aa = a < 0 ? -a : a, ab = b < 0 ? -b : b;
				if (aa > h - 7 || ab > h - 7) { // the rounded edge catches the light
					l += (255 - l) >> 2;
				} else {
					int gu = a < -third ? 0 : a > third ? 2 : 1, gv = b < -third ? 0 : b > third ? 2 : 1;
					int du = a - (gu - 1) * step, dv = b - (gv - 1) * step;
					if ((pips[side[f]] >> (gu + 3 * gv) & 1) && du * du + dv * dv < 150)
						l = l >> 4;
				}
				sum += l > 255 ? 255 : l;
			}
			if (hit)
				out[y * FX_W + x] = put_light(sum >> 2);
		}
	}
}

/* ---- a square column, wrung ---- */
FX_OVL(8)
static void column(uint32_t t, int in, uint8_t *out)
{
	for (int x = 0; x < FX_W; x++) {
		int w = (in * (fx_sin((int)(t / 9)) >> 6) >> 8) * 7 / 2; // how hard it is wrung
		int a = (int)(t / 5) + (w * (x * 2 + 1 - FX_W) >> 6) + (in * fx_sin(x * 9 + (int)(t / 4)) >> 16);
		int r = 98 + (14 * fx_sin(x * 14 - (int)(t / 3)) >> 14);
		int mid = mh * 8 + ((in * 14 >> 8) * fx_sin(x * 11 + (int)(t / 5)) >> 14);
		int sum[FX_H];
		memset(sum, 0, sizeof(sum));
		for (int k = 0; k < 4; k++) {
			int y0 = mid - (r * fx_cos(a + k * 256) >> 14), y1 = mid - (r * fx_cos(a + k * 256 + 256) >> 14);
			if (y1 <= y0)
				continue; // this side faces away
			int na = a + k * 256 + 128, ny = -fx_cos(na) >> 6, nz = fx_sin(na) >> 6;
			// the winding turns the sides a little to the left or right as well
			int nx = clampi(w >> 4, -70, 70);
			int l = lamp_any(nx, ny, nz);
			int per = (64 << 10) / (y1 - y0);
			for (int y = y0 < 0 ? 0 : y0 >> 4; y < FX_H && y * 16 < y1; y++) {
				int top = y * 16 > y0 ? y * 16 : y0, bot = y * 16 + 16 < y1 ? y * 16 + 16 : y1;
				int v = (((top + bot) >> 1) - y0) * per >> 10; // across the side
				int q = l;
				if (v < 5 || v > 59)
					q = l + ((255 - l) >> 2); // the edges shine
				else if (v > 20 && v < 44 && ((x * 16 + (int)(t / 5)) & 127) < 60)
					q = l >> 2; // holes along the middle
				sum[y] += (q > 255 ? 255 : q) * (bot - top);
			}
		}
		for (int y = 0; y < FX_H; y++)
			out[y * FX_W + x] = put_light(sum[y] >> 4);
	}
}

/* ---- solid letters ---- */
/* The lit pixels of the picture d as blocks, "deep" LEDs from front to back,
 * turned by a about the line from left to right through their middle. Every
 * half row looks along its line of sight for the first block it meets. The
 * lamp passes by at lx. */
#define DEEP (3)
FX_OVL(8)
static void letters(const uint8_t *d, int w, int h, int a, int lx, uint8_t *out)
{
	uint16_t col[FX_W];
	int sn = fx_sin(a) >> 4, cs = fx_cos(a) >> 4; // Q10
	int front = cs >= 0 ? 1 : -1, ox = (FX_W - w) / 2;
	memset(col, 0, sizeof(col));
	for (int y = 0; y < h && y < 16; y++)
		for (int x = 0; x < w; x++)
			if (pix(d, w, x, y) && (unsigned)(x + ox) < FX_W)
				col[x + ox] |= 1 << y;
	/* the rows each line of sight comes through, in turn; this is the same
	 * for every column */
	int8_t way[FX_H * 4][8];
	for (int j = 0; j < FX_H * 4; j++) {
		int py = j * 4 + 2 - mh * 8, z = 112, n = 0, last = -1, was = 0; // from the front to the back
		int v = (py * cs + z * sn) >> 6, u = (z * cs - py * sn) >> 6; // 1/256 LED: row, depth
		int dv = -(8 * sn) >> 6, du = -(8 * cs) >> 6;
		way[j][0] = -1; // the first: came in through the front there
		for (int k = 0; k < 29 && n < 6; k++, v += dv, u += du) {
			if (u <= -DEEP * 128 || u >= DEEP * 128)
				continue;
			int row = (v + h * 128) >> 8;
			if (!was)
				was = 1, way[j][0] = row >= 0 && row < h ? row : -1;
			else if (row >= 0 && row < h && row != last)
				way[j][++n] = row;
			last = row;
		}
		way[j][n + 1] = -1;
	}
	for (int x = 0; x < FX_W; x++) {
		int c = col[x];
		if (!c)
			continue;
		// the lamp stands near: what is to the side of it turns away from it
		int nx = clampi((x * 16 + 8 - lx) * 2 / 3, -150, 150);
		int flat = 70 + lamp_any(nx, front * -sn >> 2, front * cs >> 2) * 185 / 256; // never quite dark: it is to be read
		int up = sn >= 0 ? 1 : -1; // which of the small sides, above or below, looks at us
		int side = lamp_any(nx / 2, -(cs * up) >> 2, sn * up >> 2) / 2;
		for (int y = 0; y < FX_H; y++) {
			int sum = 0;
			for (int j = 0; j < 4; j++) {
				const int8_t *q = way[y * 4 + j];
				if (q[0] >= 0 && (c >> q[0] & 1)) {
					sum += flat;
					continue;
				}
				while (*++q >= 0)
					if (c >> *q & 1) {
						sum += side;
						break;
					}
			}
			out[y * FX_W + x] = put_light(sum >> 2);
		}
	}
}

/* ---- balls ---- */
/* Five balls that circle one another. From every point of a ball a line is
 * followed to the lamp: where another ball is in the way there is shadow. */
#define BALLS (5)
FX_OVL(8)
static void balls(uint32_t t, uint8_t *out)
{
	int c[BALLS][3], r[BALLS], inv[BALLS], r2[BALLS];
	for (int i = 0; i < BALLS; i++) {
		int a = (int)(t / (5 + i % 3)) + i * 205;
		c[i][0] = 270 * fx_cos(a) >> 14;
		c[i][2] = 130 * fx_sin(a) >> 14;
		c[i][1] = 44 * fx_sin((int)(t / 4) + i * 330) >> 14;
		r[i] = (i == 0 ? 78 : 48 + i * 5) * (420 + c[i][2]) / 420; // nearer ones are larger
		inv[i] = 65536 / r[i];
		r2[i] = r[i] * r[i];
	}
	// which balls can throw a shadow on which
	uint8_t shade[BALLS];
	for (int b = 0; b < BALLS; b++) {
		shade[b] = 0;
		for (int i = 0; i < BALLS; i++) {
			int dx = c[i][0] - c[b][0], dy = c[i][1] - c[b][1], dz = c[i][2] - c[b][2], rr = r[i] + r[b] + 4;
			int on = (dx * -118 + dy * -150 + dz * 170) >> 8;
			if (i != b && on > -r[b] && dx * dx + dy * dy + dz * dz - on * on < rr * rr)
				shade[b] |= 1 << i;
		}
	}
	for (int y = 0; y < FX_H; y++) {
		int in[2][BALLS]; // what is left for the way sideways in this row
		for (int k = 0; k < 2; k++)
			for (int i = 0; i < BALLS; i++) {
				int dy = y * 16 + 4 + k * 8 - mh * 8 - c[i][1];
				in[k][i] = r2[i] - dy * dy;
			}
		uint8_t here[FX_W]; // which balls an LED can see at all
		for (int x = 0; x < FX_W; x++)
			here[x] = 0;
		for (int i = 0; i < BALLS; i++) {
			int q = in[0][i] > in[1][i] ? in[0][i] : in[1][i];
			if (q <= 0)
				continue;
			q = root20(q) + 1;
			int x1 = clampi((c[i][0] + q + FX_W * 8) >> 4, -1, FX_W - 1);
			for (int x = clampi((c[i][0] - q + FX_W * 8) >> 4, 0, FX_W); x <= x1; x++)
				here[x] |= 1 << i;
		}
		for (int x = 0; x < FX_W; x++) {
			int sum = 0, see = here[x];
			if (!see)
				continue; // out is dark already
			for (int k = 0; k < 4; k++) {
				const int *left = in[k >> 1];
				int px = x * 16 + 4 + (k & 1) * 8 - FX_W * 8, py = y * 16 + 4 + (k >> 1) * 8 - mh * 8;
				int best = -9999, b = -1;
				for (int i = 0; i < BALLS; i++) {
					if (!(see >> i & 1) || left[i] <= 0)
						continue;
					int dx = px - c[i][0], q = left[i] - dx * dx;
					if (q <= 0 || c[i][2] + r[i] <= best)
						continue;
					int z = c[i][2] + root20(q);
					if (z > best)
						best = z, b = i;
				}
				if (b < 0)
					continue;
				int l = lamp((px - c[b][0]) * inv[b] >> 8, (py - c[b][1]) * inv[b] >> 8, (best - c[b][2]) * inv[b] >> 8);
				for (int i = 0; i < BALLS && l > 26; i++) {
					if (!(shade[b] >> i & 1))
						continue;
					int dx = c[i][0] - px, dy = c[i][1] - py, dz = c[i][2] - best;
					int on = (dx * -118 + dy * -150 + dz * 170) >> 8; // along the line to the lamp
					if (on > 0 && dx * dx + dy * dy + dz * dz - on * on < r2[i])
						l = 26;
				}
				sum += l > 255 ? 255 : l;
			}
			out[y * FX_W + x] = put_light(sum >> 2);
		}
	}
}

/* ---- cloth in the wind ---- */
/* The picture d on a cloth; waves run through it, stronger away from the pole
 * on the left, and what leans towards the lamp is bright. */
FX_OVL(8)
static void cloth(const uint8_t *d, int w, int h, uint32_t t, uint8_t *out)
{
	int ox = (FX_W - w) * 8, oy = (mh * 8 - h * 8);
	for (int y = 0; y < FX_H; y++) {
		for (int x = 0; x < FX_W; x++) {
			int amp = 90 + x * 4;
			int p1 = x * 34 - (int)(t * 3 / 4) + y * 14, p2 = x * 15 - (int)(t / 2) - y * 32 + 300;
			int z = (fx_sin(p1) * 3 + fx_sin(p2) * 2) >> 9; // -160..160
			int sx = ((fx_cos(p1) * 3 + fx_cos(p2) * 2) >> 9) * amp >> 8;
			int sy = ((fx_cos(p1) - fx_cos(p2) * 3) >> 9) * amp >> 8;
			int inv = 65536 / root20(sx * sx + sy * sy + 110 * 110);
			int l = lamp(sx * inv >> 8, sy * inv >> 8, 110 * inv >> 8);
			// the cloth moves up and down with its waves, so does the picture
			int px = x * 16 + 8 - ox + (z * 3 >> 5), py = y * 16 + 8 - oy + (z * amp >> 12);
			int c = 0;
			for (int k = 0; k < 4; k++) {
				int u = (px - 4 + (k & 1) * 8) >> 4, v = (py - 4 + (k >> 1) * 8) >> 4;
				if (u >= 0 && u < w && v >= 0 && v < h)
					c += pix(d, w, u, v);
			}
			// dark cloth, bright print
			l = l * (26 + c * 7 / 4) >> 7;
			out[y * FX_W + x] = put_light(l);
		}
	}
}
