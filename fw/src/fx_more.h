/* More acts for the show, all with real light. Part of fx.c; units and light
 * as in fx_solid.h. */

// soft noise, 0..255; x and y in 1/256 cells
FX_RAM2
static int noise(int x, int y)
{
	int xi = x >> 8, yi = y >> 8, fx = ease(x & 255), fy = ease(y & 255);
	int a = hash32(xi * 7919 + yi * 104729) & 255, b = hash32((xi + 1) * 7919 + yi * 104729) & 255;
	int c = hash32(xi * 7919 + (yi + 1) * 104729) & 255, d = hash32((xi + 1) * 7919 + (yi + 1) * 104729) & 255;
	a += (b - a) * fx >> 8;
	c += (d - c) * fx >> 8;
	return a + ((c - a) * fy >> 8);
}

// a point of light at (x, y), shared between the four LEDs around it, added
FX_RAM2
static void spark(uint8_t *out, int x, int y, int l)
{
	x -= 8, y -= 8;
	int xi = x >> 4, yi = y >> 4, fx = x & 15, fy = y & 15;
	for (int k = 0; k < 4; k++) {
		int px = xi + (k & 1), py = yi + (k >> 1);
		if ((unsigned)px >= FX_W || (unsigned)py >= FX_H)
			continue;
		int w = ((k & 1) ? fx : 16 - fx) * ((k >> 1) ? fy : 16 - fy);
		int v = out[py * FX_W + px] + ((l * w + 128) >> 8);
		out[py * FX_W + px] = v > 255 ? 255 : v;
	}
}

// direction of (x, y), 1/1024 turns
FX_RAM2
static int fx_atan2(int y, int x)
{
	int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
	if (!(ax | ay))
		return 0;
	int r = ax > ay ? (ay << 8) / ax : (ax << 8) / ay;
	int a = (r * (32768 + 44 * (256 - r))) >> 16;
	if (ay > ax)
		a = 256 - a;
	if (x < 0)
		a = 512 - a;
	return (y < 0 ? 1024 - a : a) & 1023;
}

/* ---- rain on water ---- */
#define DROPS (5)
FX_OVL(3)
static void water(uint32_t t, uint8_t *out)
{
	int cx[DROPS], cy[DROPS], age[DROPS];
	for (int i = 0; i < DROPS; i++) { // each falls anew every 2.6 s
		uint32_t q = t + i * 520 + 2600, h = hash32(q / 2600 * 31 + i * 7);
		age[i] = q % 2600;
		cx[i] = (h % 620) + 40;
		cy[i] = ((h >> 12) % 130) + 23;
	}
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int px = x * 16 + 8, py = y * 16 + 8;
			int sx = fx_cos(px * 3 / 4 + (int)(t / 6) + py) >> 10, sy = fx_cos(py * 3 - (int)(t / 5) + px / 3) >> 10;
			for (int i = 0; i < DROPS; i++) {
				int dx = px - cx[i], dy = py - cy[i], front = age[i] / 5;
				if (dx > front || dx < -front)
					continue;
				int r = root20(dx * dx + dy * dy) + 1, in = front - r;
				if (in < 0 || in > 200)
					continue;
				// highest at the front, and all of it calms down with time
				int a = (2600 - age[i]) * (200 - in) / 1500;
				a = a * (in < 16 ? in : 16) >> 4;
				int s = fx_sin(in * 14) * a >> 14;
				sx += s * dx / r;
				sy += s * dy / r;
			}
			out[y * FX_W + x] = put_light(lamp_any(sx, sy, 150));
		}
}

/* ---- a flight through a pipe ---- */
FX_OVL(3)
static void pipe(uint32_t t, uint8_t *out)
{
	int fx = 230 * fx_sin((int)(t / 9)) >> 14, fy = 40 * fx_sin((int)(t / 6)) >> 14; // its far end wanders
	int side = (int)(t / 6); // where the lamp is
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int sum = 0;
			for (int k = 0; k < 2; k++) {
				int px = x * 16 + 4 + k * 8 - FX_W * 8, py = y * 16 + 4 + k * 8 - mh * 8;
				int dx = px - fx, dy = py - fy;
				int r = root20(dx * dx + dy * dy) + 1;
				// near the viewer the pipe is around the display's middle again
				int m = r > 330 ? 0 : 330 - r;
				dx = px - (fx * m / 330), dy = py - (fy * m / 330);
				r = root20(dx * dx + dy * dy) + 1;
				int a = fx_atan2(dy, dx), z = 26000 / (r + 6);
				int u = (a + (z >> 2)) & 127, v = (z + (int)(t / 3)) & 255; // eight plates around
				int l = 128 + (fx_cos(a - side) * 100 >> 14); // lit from one side
				if (u < 12 || v < 26)
					l = l / 6; // the joints
				else if (u < 26 || v < 56)
					l = l + (255 - l) / 3; // bevels that catch the light
				else if (((a + (z >> 2)) >> 7 ^ (z + (int)(t / 3)) >> 8) & 1)
					l = l * 5 >> 3;
				sum += l * clampi(r - 6, 0, 150) / 150; // the far end is dark
			}
			out[y * FX_W + x] = put_light(sum >> 1);
		}
}

/* ---- Saturn ---- */
FX_OVL(3)
static void saturn(uint32_t t, uint8_t *out)
{
	int roll = 26 * fx_sin((int)(t / 14)) >> 14, open = 60 + (22 * fx_sin((int)(t / 11) + 100) >> 14); // of 256
	int c = fx_cos(roll) >> 6, s = fx_sin(roll) >> 6, R = 82, spin = (int)(t / 3), flat = 65536 / open;
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int sum = 0;
			for (int k = 0; k < 4; k++) {
				int px = x * 16 + 4 + (k & 1) * 8 - FX_W * 8, py = y * 16 + 4 + (k >> 1) * 8 - mh * 8, l = 0;
				int u = (px * c + py * s) >> 8, v = (py * c - px * s) >> 8;
				int V = v * flat >> 8, q = u * u + v * v;
				int rho = V > -340 && V < 340 ? root20(u * u + V * V) : 999, ring = 0;
				if (rho > 112 && rho < 310) {
					ring = 66 + (hash32(rho / 26) & 63); // bands
					if (rho > 216 && rho < 244)
						ring = 0; // the gap
					ring = ring * (rho > 294 ? 310 - rho : 16) >> 4;
				}
				if (q < R * R && (V <= 0 || !ring)) {
					int z = root20(R * R - q);
					l = lamp(px * 256 / R, py * 256 / R, z * 256 / R);
					int band = v * 6 + (noise(u * 6 + spin, v * 30) >> 2);
					l = (l + (l >> 2)) * (200 + (fx_sin(band * 2) >> 9)) >> 8;
				} else if (ring) {
					// the planet's shadow lies on the far side, to the right
					int sh = V < 0 && u > -20 && u < 120 + V / 3;
					l = sh ? ring >> 3 : ring;
				} else if (!k) {
					uint32_t h = hash32((x + (int)(t / 700)) * 97 + y * 1009);
					if (h % 41 == 0)
						l = 60 + (h >> 24) + ((fx_sin((int)(t / 2) + (h >> 8)) * 40) >> 14);
				}
				sum += l > 255 ? 255 : l;
			}
			out[y * FX_W + x] = put_light(sum >> 2);
		}
}

/* ---- the ball of 1984 ---- */
FX_OVL(4)
static void boing(uint32_t t, uint8_t *out)
{
	int R = 80, way = FX_W * 16 - 2 * R, q = (int)(t / 5) % (2 * way);
	int cx = R + (q < way ? q : 2 * way - q), spin = (q < way ? 1 : -1) * (int)(t * 2 / 3);
	int hop = (int)(t % 900) - 450, cy = FX_H * 16 - R + 4 - 22 + 22 * hop * hop / 202500 + mh * 8 - 88;
	int inv = 65536 / R;
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int sum = 0;
			// the wall behind: a grid, and the ball's shadow on it
			int wall = (x % 6 == 1 || y % 5 == 0) ? 46 : 12;
			int sx = x * 16 + 8 - cx - 60, sy = y * 16 + 8 - cy - 22;
			if (sx * sx + sy * sy < R * R)
				wall = wall / 5;
			for (int k = 0; k < 4; k++) {
				int dx = x * 16 + 4 + (k & 1) * 8 - cx, dy = y * 16 + 4 + (k >> 1) * 8 - cy, in = R * R - dx * dx - dy * dy;
				if (in <= 0) {
					sum += wall;
					continue;
				}
				int nx = dx * inv >> 8, ny = dy * inv >> 8, nz = root20(in) * inv >> 8;
				int l = lamp(nx, ny, nz);
				// its axis leans; four rows of squares, eight around
				int ax = (nx * 243 + ny * 80) >> 8, ay = (ny * 243 - nx * 80) >> 8;
				int lon = (fx_atan2(ax, nz) + spin) >> 7, lat = (ay + 256) >> 7;
				sum += ((lon ^ lat) & 1) ? l * 60 >> 8 : l + ((255 - l) >> 2);
			}
			out[y * FX_W + x] = put_light(sum >> 2);
		}
}

/* ---- Newton's cradle ---- */
FX_OVL(4)
static void cradle(uint32_t t, uint8_t *out)
{
	int R = 48, cx[5], cy[5];
	int ph = (int)(t * 2 / 3) & 1023, sw = fx_cos(ph); // one swing to and fro in 1.5 s
	for (int i = 0; i < 5; i++) {
		int a = i == 0 && sw < 0 ? sw : i == 4 && sw > 0 ? sw : 0;
		int an = a * 150 >> 14; // 1/1024 turns
		cx[i] = FX_W * 8 + (i - 2) * 2 * R + (210 * fx_sin(an) >> 14);
		cy[i] = mh * 8 - 84 + (126 * fx_cos(an) >> 14);
	}
	int inv = 65536 / R;
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int sum = 0;
			for (int k = 0; k < 4; k++) {
				int px = x * 16 + 4 + (k & 1) * 8, py = y * 16 + 4 + (k >> 1) * 8, l = 0;
				for (int i = 0; i < 5; i++) {
					int dx = px - cx[i], dy = py - cy[i], in = R * R - dx * dx - dy * dy;
					if (in > 0) {
						l = lamp(dx * inv >> 8, dy * inv >> 8, root20(in) * inv >> 8);
						for (int j = 0; j < i; j++) // the one on its left takes some of its light
							if (cx[i] - cx[j] < 2 * R + 6 && dx < -18)
								l = l * 3 >> 2;
						break;
					}
					// the string, up to where it hangs
					int top = FX_W * 8 + (i - 2) * 2 * R, hy = cy[i] - (mh * 8 - 160);
					int at = top + (cx[i] - top) * (py - (mh * 8 - 160)) / (hy + 1);
					if (py < cy[i] && px - at < 5 && px - at > -5)
						l = 62;
				}
				sum += l > 255 ? 255 : l;
			}
			out[y * FX_W + x] = put_light(sum >> 2);
		}
}

/* ---- over the mountains ---- */
/* noise() along a line of constant y: the four corners of a cell are only
 * worked out when x comes into the next one */
typedef struct { int yi, fy, xi, a, b; } nrow_t;
static inline __attribute__((always_inline)) int corner(const nrow_t *r, int xi)
{
	int a = hash32(xi * 7919 + r->yi * 104729) & 255, c = hash32(xi * 7919 + (r->yi + 1) * 104729) & 255;
	return a * 256 + (c - a) * r->fy;
}
static inline __attribute__((always_inline)) void nrow(nrow_t *r, int y)
{
	r->yi = y >> 8, r->fy = ease(y & 255), r->xi = -99999;
}
static inline __attribute__((always_inline)) int nrow_at(nrow_t *r, int x)
{
	int xi = x >> 8, f = x & 255;
	if (xi != r->xi) {
		r->a = xi == r->xi + 1 ? r->b : corner(r, xi);
		r->b = corner(r, xi + 1);
		r->xi = xi;
	}
	f = (f * f >> 8) * (768 - 2 * f) >> 8;
	return (r->a + ((r->b - r->a) * f >> 8)) >> 8;
}

FX_OVL(5)
static void hills(uint32_t t, uint8_t *out)
{
	int cz = (int)(t * 3 / 4), sway = 900 * fx_sin((int)(t / 12)) >> 14;
	int16_t low[FX_W], acc[FX_H][FX_W]; // low: everything below is drawn already, 1/16 LED
	for (int x = 0; x < FX_W; x++) {
		low[x] = FX_H * 16;
		for (int y = 0; y < FX_H; y++)
			acc[y][x] = 0;
	}
	int z = 200, step = 34;
	for (int k = 0; k < 34; k++) { // from the front to the back
		int wz = cz + z, over = z / 4, haze = clampi(2700 - z, 200, 2300), far = clampi(z - 1300, 0, 1400) / 40;
		int rise = (92 << 8) / over, stretch = (z << 8) / 52;
		nrow_t big, sun, small;
		nrow(&big, wz >> 1);
		nrow(&sun, (wz + 30) >> 1);
		nrow(&small, wz + 9000);
		for (int x = 0; x < FX_W; x++) {
			if (low[x] <= 0)
				continue;
			int wx = sway + ((2 * x + 1 - FX_W) * stretch >> 8) + 40000;
			int fine = nrow_at(&small, wx) >> 2, h = nrow_at(&big, wx >> 1) + fine;
			// seen from above the peaks: high ground is higher up on the display
			int sy = 40 + ((330 - h) * rise >> 8);
			if (sy >= low[x])
				continue;
			int e = nrow_at(&sun, (wx + 60) >> 1) + fine; // towards the sun, on the right
			int top = sy < 0 ? 0 : sy;
			int l = clampi(84 + (h - e) * 13 + ((fine - 32) >> 1), 8, 235); // its slope towards the sun
			if (h > 215)
				l += (255 - l) * (h - 215) / 110; // snow
			l = l * haze / 2300 + far;
			for (int y = top >> 4; y < FX_H && y * 16 < low[x]; y++) {
				int a = y * 16 > top ? y * 16 : top, b = y * 16 + 16 < low[x] ? y * 16 + 16 : low[x];
				if (b > a)
					acc[y][x] += l * (b - a);
			}
			low[x] = top;
		}
		z += step;
		step += step >> 4;
	}
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int sky = clampi(low[x] - y * 16, 0, 16); // how much of this LED is still open
			int l = 0;
			if (sky) {
				int dx = x * 16 + 8 - 560, dy = y * 16 + 8 - 26, d = root20(dx * dx + dy * dy);
				l = 8 + y * 3 + (d < 26 ? 235 : clampi(150 - d, 0, 120)); // the sun and its glow
			}
			out[y * FX_W + x] = put_light((acc[y][x] + l * sky) >> 4);
		}
}

/* ---- faster than light ---- */
FX_OVL(5)
static void stars(uint32_t t, uint32_t dur, uint8_t *out)
{
	// slow, then faster and faster, the stars drawn out into lines
	int v = clampi((int)t * 256 / (int)(dur * 2 / 3), 0, 256);
	uint32_t way = t / 3 + (uint32_t)((uint64_t)t * t * 3 / 4 / dur) * (1 + (t > 0));
	int cx = FX_W * 8 + (70 * fx_sin((int)(t / 8)) >> 14), cy = mh * 8 + (20 * fx_cos((int)(t / 6)) >> 14);
	for (int i = 0; i < 110; i++) {
		uint32_t h = hash32(i * 53 + 11);
		int z = 1023 - (int)((way + (h >> 20)) & 1023), a = h & 1023, r = 60 + ((h >> 10) & 255);
		int len = 1 + (v * v >> 13), l = (1023 - z) * 150 >> 10;
		for (int k = 0; k <= len; k++) {
			int zz = z + 24 + k * 9;
			int q = r * 200 / zz;
			int x = cx + (q * fx_cos(a) >> 12), y = cy + (q * fx_sin(a) >> 13);
			if ((unsigned)(x + 16) > FX_W * 16 + 32 || (unsigned)(y + 16) > FX_H * 16 + 32)
				continue;
			spark(out, x, y, l * (len + 1 - k) / (len + 1));
		}
	}
}

/* ---- fire ---- */
/* Burns from the lower edge; with a picture its lit pixels stand in it. */
FX_OVL(5)
static void blaze(const uint8_t *d, int w, int h, uint32_t t, uint8_t *out)
{
	int ox = (FX_W - w) / 2, oy = (mh - h) >> 1;
	for (int y = 0; y < FX_H; y++) {
		int up = FX_H - 1 - y;
		for (int x = 0; x < FX_W; x++) {
			int lean = fx_sin(up * 40 + (int)(t / 3) + x * 9) >> 9;
			int n = noise(x * 52 + lean * up / 6, y * 38 + (int)(t * 5 / 8)) * 5;
			n += noise(x * 105 + 9000 + lean * up / 5, y * 70 + (int)(t * 9 / 8)) * 3;
			int l = (n >> 3) + 98 - up * 19;
			l = clampi(l, 0, 255);
			l = l * l >> 8; // hot and bright below, dark between the tongues
			if (d) {
				int near = 0;
				for (int k = 0; k < 9; k++) {
					int u = x - ox + k % 3 - 1, v = y - oy + k / 3 - 1;
					if (u >= 0 && u < w && v >= 0 && v < h && pix(d, w, u, v))
						near |= k == 4 ? 2 : 1;
				}
				// the letters glow, hotter at the bottom, with a dark edge around them
				l = near & 2 ? 175 + (n >> 6) + y * 5 : near ? l >> 3 : l >> 1;
			}
			out[y * FX_W + x] = put_light(l);
		}
	}
}

/* ---- wax in a lamp ---- */
/* Blobs whose humps add up; where the sum is high enough there is wax, and
 * its height above the edge gives the way the surface faces. */
#define WAX (6)
FX_OVL(6)
static void wax(uint32_t t, uint8_t *out)
{
	int cx[WAX], cy[WAX], rec[WAX];
	for (int i = 0; i < WAX; i++) {
		cx[i] = FX_W * 8 + (330 * fx_sin((int)(t / (15 + i * 2)) + i * 390) >> 14);
		cy[i] = mh * 8 + (62 * fx_cos((int)(t / (9 + i % 4)) + i * 230) >> 14);
		int r = 108 + i * 9 % 40;
		rec[i] = (1 << 22) / (r * r);
	}
	for (int y = 0; y < FX_H; y++)
		for (int x = 0; x < FX_W; x++) {
			int sum = 0;
			for (int k = 0; k < 2; k++) {
				int px = x * 16 + 4 + k * 8, py = y * 16 + 4 + k * 8, f = 0, gx = 0, gy = 0;
				for (int i = 0; i < WAX; i++) {
					int dx = px - cx[i], dy = py - cy[i];
					int u = 4096 - ((dx * dx + dy * dy) * rec[i] >> 10);
					if (u <= 0)
						continue;
					f += u * u >> 12;
					int s = u * rec[i] >> 10;
					gx += dx * s;
					gy += dy * s;
				}
				int e = f - 1250;
				if (e <= 0)
					continue;
				// steep at the edge, flat on top: as if every hump were round
				int g = root20((gx >> 7) * (gx >> 7) + (gy >> 7) * (gy >> 7)) + 1;
				int flat = clampi(e * 330 / (e + 1500), 0, 256), nz = root20(flat * (512 - flat)), side = 256 - flat;
				sum += lamp((gx >> 7) * side / g, (gy >> 7) * side / g, nz);
			}
			out[y * FX_W + x] = put_light(sum >> 1);
		}
}

/* ---- sparks ---- */
/* A burst, out of which a galaxy forms; it turns, and then its stars fly
 * together into the word d and light it up. */
FX_OVL(6)
static void nova(const uint8_t *d, int w, int h, uint32_t t, uint32_t dur, uint8_t *out)
{
	uint8_t wx[200], wy[200];
	int lit = 0, ox = (FX_W - w) / 2, oy = (mh - h) >> 1, n = 200;
	for (int i = 0; i < w * h && lit < 200; i++)
		if (pix(d, w, i, 0))
			wx[lit] = i % w, wy[lit] = i / w, lit++;
	int go = (int)dur - 6200; // when they set out for the word
	int solid = clampi(((int)t - go - 1900) * 256 / 500, 0, 256);
	for (int i = 0; i < n && lit; i++) {
		uint32_t s = hash32(i * 77 + 5);
		int r = 14 + ((s & 255) * ((s >> 8) & 255) >> 8);
		int a = (i & 1) * 512 - r * 2 + (int)((s >> 16) & 127) + (int)(t * 40 / (r + 90));
		int gx = r * 13 * fx_cos(a) >> 17, gy = r * 5 * fx_sin(a) >> 18;
		int out0 = clampi((int)t * 256 / 1500, 0, 256);
		out0 = 256 - ((256 - out0) * (256 - out0) >> 8); // thrown out: fast at first
		gx = (gx * 3 >> 1) * out0 >> 8, gy = gy * out0 >> 8;
		int j = i * 97 % n * lit / n;
		int hx = (ox + wx[j]) * 16 + 8 - FX_W * 8, hy = (oy + wy[j]) * 16 + 8 - mh * 8;
		int f = ease(clampi(((int)t - go - (int)((s >> 20) % 700)) * 256 / 1300, 0, 256));
		int curl = fx_sin(f * 2) >> 8;
		int x = gx + ((hx - gx) * f >> 8) + (curl * ((int)(s & 255) - 128) >> 6);
		int y = gy + ((hy - gy) * f >> 8) + (curl * ((int)((s >> 8) & 63) - 32) >> 6);
		int l = 24 + (s >> 26) + (f * 110 >> 8);
		spark(out, FX_W * 8 + x, mh * 8 + y, l * (256 - solid) >> 8);
	}
	if (solid) // the word is lit by a light that passes
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				if (pix(d, w, x, y) && (unsigned)(y + oy) < FX_H && (unsigned)(x + ox) < FX_W) {
					int g = (x + ox + y) * 16 - (int)((t - go) / 2 % 1300) + 200;
					g = g < 0 ? -g : g;
					int l = (110 + y * 6 + clampi(130 - g, 0, 100)) * solid >> 8;
					uint8_t *o = out + (y + oy) * FX_W + x + ox;
					*o = l > *o ? l : *o;
				}
	if (t < 700) { // it begins with a flash
		int l = t < 60 ? 255 : 255 - (int)(t - 60) * 255 / 640;
		for (int i = 0; i < FX_W * FX_H; i++)
			out[i] = put_light(out[i] + (l * l >> 8));
	}
}

static void solid(const uint8_t *st, uint32_t t, uint32_t dur, uint8_t *out)
{
	int w = 0, h = 0;
	const uint8_t *d = st[19] ? img(st[19] - 1, &w, &h) : 0;
	int16_t m[9];
	fx_fine = 1;
	int left = (int)(dur - t);
	int in = ease(clampi((int)t * 256 / 900, 0, 256)), en = ease(clampi(left * 256 / 700, 0, 256));
	if (st[0] == K_LETTERS && d) {
		// a quick turn, then they sway until the next one
		int q = (int)(t % 3800), a = ease(clampi(q * 256 / 1300, 0, 256)) * 4;
		a += 30 + (75 * fx_sin((int)(t / 2)) >> 14); // leaning back: towards the light
		letters(d, w, h, a, FX_W * 8 - (420 * fx_cos((int)(t / 3)) >> 14), out);
	} else if (st[0] == K_CLOTH && d) {
		cloth(d, w, h, t, out);
	} else if (st[0] == K_WATER) {
		water(t0 + t, out);
	} else if (st[0] == K_PIPE) {
		pipe(t, out);
	} else if (st[0] == K_SATURN) {
		saturn(t, out);
	} else if (st[0] == K_BOING) {
		boing(t, out);
	} else if (st[0] == K_CRADLE) {
		cradle(t, out);
	} else if (st[0] == K_HILLS) {
		hills(t, out);
	} else if (st[0] == K_STARS) {
		stars(t, dur, out);
	} else if (st[0] == K_BLAZE) {
		blaze(d, w, h, t, out);
	} else if (st[0] == K_WAX) {
		wax(t, out);
	} else if (st[0] == K_NOVA && d) {
		nova(d, w, h, t, dur, out);
	} else if (st[0] == K_BALLS) {
		balls(t, out);
	} else if (st[0] == K_COLUMN) {
		column(t, in, out);
	} else if (st[0] == K_DICE) {
		// three dice roll through from left to right, one after the other, and bounce
		for (int i = 0; i < 3; i++) {
			int a = (int)t + i * 700;
			int way = FX_W * 16 + 240, x = (int)(((int64_t)a * way) / 2100 + i * 3) % way - 120;
			int hop = (a + i * 230) % 700 - 350; // it jumps
			int cy = mh * 8 + 26 - 44 + (int)(44 * (int64_t)hop * hop / 122500);
			turned(a * 2 / 3 + i * 300, a / 2 + i * 170, a * 5 / 9 + i * 90, m);
			die(m, x, cy, st[12] ? st[12] : 50, out);
		}
	} else if (st[0] == K_TUBE) {
		int mix = clampi(((int)t - rd16(st + 4)) * 256 / rd16(st + 6), 0, 256);
		int k0 = st[12], k1 = st[13];
		mix = ease(mix);
		uint32_t c = t0 + t; // the turning goes on from one step to the next
		// the helix turns about its long axis, donuts about all three
		int f = k0 == C_DONUT ? 256 - mix : k1 == C_DONUT ? mix : 0;
		turned((int)(c / 5) & 1023, (f * fx_sin((int)(c / 6)) >> 14) , ((f + 14) * fx_sin((int)(c / 8) + 200) >> 14), m);
		int r0 = k0 == C_DONUT ? 32 : 26;
		int r1 = k1 == C_DONUT ? 32 : 26;
		tube(k0, k1, mix, c, m, FX_W * 8, r0 + ((r1 - r0) * mix >> 8), f == 256 ? 200 : 244, out);
	}
	if (((st[17] & 1 && in < 256) || (st[17] & 2 && en < 256))) {
		int l = (st[17] & 1) && in < 256 ? in : en;
		for (int i = 0; i < FX_W * FX_H; i++)
			out[i] = (out[i] * l + 128) >> 8;
	}
}
