#include "CH58x_common.h"
#include "CH58x_sys.h"
#include "sched.h"

#include "leddrv.h"
#include "button.h"
#include "bmlist.h"
#include "resource.h"
#include "animation.h"
#include "font.h"
#include "font3x5.h"
#if HW_KEY_COUNT == 4
#include "auxbtn.h"
#endif

#include "power.h"
#include "data.h"
#include "config.h"
#include "debug.h"

#include "usb/usb.h"
#include "legacyctrl.h"
#include "fx.h"
#ifdef BADGE_RADIO
#include "radio.h"
#include "peers.h"
#include "wall.h"
#endif

#define NEXT_STATE(v, min, max) \
				(v)++; \
				if ((v) >= (max)) \
					(v) = (min)

enum MODES {
	MENU = 0,
    NORMAL,
    DOWNLOAD,
    CLOCK,
	GAME,
	POWER_OFF,
    MODES_COUNT,
};

#define ANI_BASE_SPEED_T      (200000) // uS
#define ANI_MARQUE_SPEED_T    (100000) // uS
#define ANI_FLASH_SPEED_T     (500000) // uS
#define SCAN_BOOTLD_BTN_SPEED_T         (200000) // uS
#define ANI_SPEED_STRATEGY(speed_level) \
				(ANI_BASE_SPEED_T - ((speed_level) \
				* ANI_BASE_SPEED_T / 8))

#define ANI_NEXT_STEP       (1 << 0)
#define ANI_MARQUE          (1 << 1)
#define ANI_FLASH           (1 << 2)
#define SCAN_BOOTLD_BTN     (1 << 3)
#define BLE_NEXT_STEP       (1 << 4)
#define CLOCK_TICK          (1 << 5)
#define STOPWATCH_TICK  	(1 << 6)
#define BLE_OFF_DONE 		(1 << 7)
#define GREY_NEXT           (1 << 8) // next picture of the stored grey animation
#define BRIGHT_SAVE         (1 << 9) // KEY1 left alone for a while: note the brightness

/* Brightness, stepped through with KEY1: 3 = full. Grey pictures and scenes
 * have their levels scaled; 1-bit messages use badge_cfg.led_brightness.
 * Kept in a page of the data flash: 'B', grey step, 1-bit step. */
#define BRIGHT_ADDR         (0x7300)
static uint8_t grey_bright = 3;
static uint8_t grey_lut[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

/* Stored grey animation, in the data flash between the legacy pictures
 * (offset 0, at most 8192 + 64 bytes) and the settings (near the end):
 *   8 bytes: "xgr1", number of pictures (16 bit, low byte first), 2 x zero
 *   then per picture GREY_PIC_SIZE bytes: time on display in units of 20 ms
 *   (1 .. 255), then 242 bytes of levels packed as in stream_grey(). */
#define GREY_STORE_OFFS     (0x2400)
#define GREY_STORE_END      (0x7000) // the update bookkeeping of the two-slot layout sits at 0x7000
#define GREY_PIC_SIZE       (1 + LED_COLS * LED_ROWS / 2)
#define GREY_PIC_MAX        ((GREY_STORE_END - GREY_STORE_OFFS - 8) / GREY_PIC_SIZE)
/* The big store: the upper half of the code flash, which the firmware
 * (about 190 KiB, from address 0) does not reach. tools/build-fw.sh refuses
 * an image that grows into it. Same layout as in the data flash. */
#define GREY_ROM_BLOCK      (4096)
/* A new firmware image waits here, behind the scene, until it has been
 * checked; then fw_apply() copies it over the running one. (Until
 * 2026-12-29 this was a store for 943 grey pictures.) */
#define UPD_OFFS            (0x38000)
#define UPD_END             (0x70000)
/* Below it, the scene for the effects engine (fx.c): "xfx1", length (16 bit),
 * two zero bytes, then the scene. tools/build-fw.sh keeps the firmware below. */
#define FX_OFFS             (0x34000)
#define FX_END              (0x38000)
#define FX_FRAME_TICKS      (40) // 25 ms: 40 pictures a second



static tmosTaskID common_taskid = INVALID_TASK_ID ;

volatile uint16_t fb[LED_COLS] = {0};

/* Grey picture: two buffers of GREY_PLANES bit planes. The display shows
 * grey_fb[grey_front] while grey_on is set; the other one is filled by
 * stream_grey() and swapped in on commit, so a half-received picture never
 * shows. While grey_on is 0 the display works exactly as before, from fb[]. */
/* The third buffer is for the effects engine only: one on show, one waiting
 * for the display's next sweep, one to draw the next picture into. */
#ifdef GREY_FINE
static fine_t fine_fb[3];
static uint8_t fine_lut[256];           // brightness as the eye sees it -> light
static uint8_t still_lv[LED_COLS * LED_ROWS]; // levels of a streamed or stored picture
#else
volatile uint16_t grey_fb[3][GREY_PLANES][LED_COLS];
#endif
volatile uint8_t grey_front, grey_on;
static uint8_t grey_playing; // the stored animation is running
static uint16_t grey_n, grey_i;
static uint8_t grey_fx;  // what is playing is drawn by the effects engine
static uint8_t fx_ticks;  // time per picture of the scene playing, in system ticks
/* The engine's finished picture waits here (buffer number + 1) until the
 * display starts its next sweep, so no sweep shows half of two pictures. */
volatile uint8_t grey_swap;
volatile int mode, is_play_sequentially = 1;

__HIGH_CODE

static void mode_setup_normal();

#define LED_TICK ((FREQ_SYS / 2000) / 2) // 4 kHz
// same three writes as TMR0_TimerInit(): new period, counting from 0
#define TMR0_RESTART(end) do { \
		R32_TMR0_CNT_END = (end); \
		R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR; \
		R8_TMR0_CTRL_MOD = RB_TMR_COUNT_EN; \
	} while (0)
static void bright_save();
static void grey_play_step();
static int grey_play_start();
static void back_to_normal();

__HIGH_CODE
static void bm_transition()
{
	if (is_play_sequentially) {
		is_play_sequentially = 0;
		bmlist_gohead();
		return;
	}

	bmlist_current()->anim_step = 0;
	bmlist_gonext();
	if (bmlist_current() == bmlist_head()) {
		is_play_sequentially = 1;
		return;
	}
}
void play_splash(xbm_t *xbm, int col, int row, int spT)
{
	while (ani_xbm_scrollup_pad(xbm, 11, 11, 11, fb, 0, 0) != 0) {
		DelayMs(spT);
	}
}

void load_bmlist()
{
	data_legacy_t header;
	data_get_header(&header);
	if (memcmp(header.header, "wang", 5))
		return; // There is no bitmap stored in flash

	bm_t *curr_bm = bmlist_current();

	for (int i=0; i<8; i++) {
		bm_t *bm = flash2newbm(i);
		if (bm == NULL)
			continue;
		bmlist_append(bm);
	}
	bmlist_gonext();

	bmlist_drop(curr_bm);
}

static uint16_t common_tasks(tmosTaskID task_id, uint16_t events)
{
	static int marque_step, flash_step;

	if (events & BRIGHT_SAVE) {
		bright_save();
		return events ^ BRIGHT_SAVE;
	}

	if (events & GREY_NEXT) {
		if (grey_playing)
			grey_play_step();
		return events ^ GREY_NEXT;
	}

	if(events & ANI_NEXT_STEP) {

		static int (*animations[])(bm_t *bm, uint16_t *fb) = {
			ani_scroll_left,
			ani_scroll_right,
			ani_scroll_up,
			ani_scroll_down,
			ani_fixed,
			ani_animation,
			ani_snowflake,
			ani_picture,
			ani_laser
		};

		bm_t *bm = bmlist_current();
		if (animations[LEGACY_GET_ANIMATION(bm->modes)])
			if (animations[LEGACY_GET_ANIMATION(bm->modes)](bm, fb) == 0
				&& is_play_sequentially) {
				bm->anim_step = 0;
				bmlist_gonext();
			}
		if (bm->is_flash) {
			ani_flash(bm, fb, flash_step);
		}
		if (bm->is_marquee) {
			ani_marque(bm, fb, marque_step);
		}

		uint32_t t = ANI_SPEED_STRATEGY(LEGACY_GET_SPEED(bm->modes));
		tmos_start_task(common_taskid, ANI_NEXT_STEP, t / 625);

		return events ^ ANI_NEXT_STEP;
	}

	if (events & ANI_MARQUE) {
		bm_t *bm = bmlist_current();
		marque_step++;
		if (bm->is_marquee) {
			ani_marque(bm, fb, marque_step);
		}

		return events ^ ANI_MARQUE;
	}

	if (events & SCAN_BOOTLD_BTN) {
		static uint32_t hold;
		hold = isPressed(KEY2) ? hold + 1 : 0;
		/* upstream jumped to address 0 here ("bootloader button"). On this
		 * board that hangs the badge with a dark display until a reset
		 * (seen 2026-12-28), so holding KEY2 no longer does it. */
		(void)hold;

		return events ^ SCAN_BOOTLD_BTN;
	}

	if (events & ANI_FLASH) {
		bm_t *bm = bmlist_current();
		flash_step++;

		if (bm->is_flash) {
			ani_flash(bm, fb, flash_step);
		}
		if (bm->is_marquee) {
			ani_marque(bm, fb, marque_step);
		}

		return events ^ ANI_FLASH;
	}

	if (events & BLE_OFF_DONE) {
		back_to_normal();
		return events ^ BLE_OFF_DONE;
	}

	return 0;
}

static void spawn_tasks()
{
	common_taskid = TMOS_ProcessEventRegister(common_tasks);

	tmos_start_reload_task(common_taskid, ANI_MARQUE, ANI_MARQUE_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, ANI_FLASH, ANI_FLASH_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, SCAN_BOOTLD_BTN,
				SCAN_BOOTLD_BTN_SPEED_T / 625);
	tmos_start_task(common_taskid, ANI_NEXT_STEP, 500000 / 625);
}

static void start_normal_animation()
{
	tmos_start_reload_task(common_taskid, ANI_MARQUE, ANI_MARQUE_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, ANI_FLASH, ANI_FLASH_SPEED_T / 625);
	tmos_start_task(common_taskid, ANI_NEXT_STEP, 500000 / 625);
}

static void resume_from_streaming()
{
	start_normal_animation();
}

static void stop_all_animation()
{
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_stop_task(common_taskid, ANI_MARQUE);
	tmos_stop_task(common_taskid, ANI_FLASH);
	tmos_stop_task(common_taskid, GREY_NEXT);
	grey_playing = 0;
	grey_fx = 0;
	grey_swap = 0;
	grey_on = 0;
	memset(fb, 0, sizeof(fb));
}

int streaming_enabled;

uint8_t streaming_setting(uint8_t *params, uint16_t len)
{
	if (params[0] == 0x00) { // enter streaming mode
		stop_all_animation();
		streaming_enabled = 1;
	} else if (params[0] == 0x01) { // return to normal mode
		resume_from_streaming();
		streaming_enabled = 0;
	}
	return 0;
}

static void bright_apply()
{
	static const uint8_t top[4] = { 2, 4, 8, 15 };
	int t = top[grey_bright & 3];

#ifdef GREY_FINE
	for (int l = 1; l < 16; l++)
		grey_lut[l] = l * 17 * t / 15;
	/* about v to the power of 2.2: 0.8 v^2 + 0.2 v^3. All shades stay
	 * apart when the display is made darker. */
	for (int v = 0; v < 256; v++) {
		int d = (v * v * (1020 + v) / 1275 * t / 15 + 127) / 255;
		fine_lut[v] = !d && v > 9 ? 1 : d;
	}
#else
	for (int l = 1; l < 16; l++) // what is lit stays lit, but for the faintest
		grey_lut[l] = (l * t + 10) / 15;
#endif
}

static void bright_save()
{
	uint32_t w = 'B' | (grey_bright << 8) | ((badge_cfg.led_brightness & 3) << 16), old;

	EEPROM_READ(BRIGHT_ADDR, &old, 4);
	if (old == w)
		return;
	EEPROM_ERASE(BRIGHT_ADDR, EEPROM_PAGE_SIZE);
	EEPROM_WRITE(BRIGHT_ADDR, &w, 4);
}

static void bright_load()
{
	uint32_t w;

	EEPROM_READ(BRIGHT_ADDR, &w, 4);
	if ((w & 0xff) == 'B') {
		grey_bright = (w >> 8) & 3;
		badge_cfg.led_brightness = (w >> 16) & 3;
	}
	bright_apply();
}

/* KEY1 pressed: one step darker, after the darkest full light again */
int grey_key1()
{
	if (grey_on || grey_playing) {
		grey_bright = (grey_bright + 3) & 3;
		bright_apply();
	} else {
		badge_cfg.led_brightness = (badge_cfg.led_brightness + 3) & 3;
	}
	tmos_start_task(common_taskid, BRIGHT_SAVE, 3000000 / 625);
	return 1;
}

/* KEY2 pressed while a grey animation plays: go on to the next thing there
 * is to show, in a circle: scene, stored pictures, messages. Returns 0 only
 * when messages are next; the caller then leaves the grey display. */


/* Leave the grey display (streamed or stored) and show what the current
 * mode normally shows. Called on any button press and on "leave". */
void grey_off()
{
	if (!grey_on && !grey_playing)
		return;
	tmos_stop_task(common_taskid, GREY_NEXT);
	grey_playing = 0;
	grey_on = 0;
	streaming_enabled = 0;
	if (mode == NORMAL)
		start_normal_animation();
}

/* levels packed 4 bits each (high half of a byte first), column by column,
 * top to bottom -> bit planes of grey_fb[buf] */
static void grey_unpack(int buf, int col, int pairs, const uint8_t *d)
{
#ifdef GREY_FINE
	(void)buf;
	for (int n = 0; n < pairs * 2 * LED_ROWS; n++)
		still_lv[n % LED_ROWS * LED_COLS + col + n / LED_ROWS] = (n & 1) ? (d[n >> 1] & 0x0f) : (d[n >> 1] >> 4);
#else
	for (int n = 0; n < pairs * 2 * LED_ROWS; n++) {
		int lvl = (n & 1) ? (d[n >> 1] & 0x0f) : (d[n >> 1] >> 4);
		lvl = grey_lut[lvl];
		int c = col + n / LED_ROWS, row = n % LED_ROWS;
		for (int p = 0; p < GREY_PLANES; p++) {
			uint16_t v = grey_fb[buf][p][c] & ~(1 << row);
			grey_fb[buf][p][c] = v | (((lvl >> p) & 1) << row);
		}
	}
#endif
}

/* number of pictures of a complete stored animation, or 0 */


/* KEY2 pressed: a scene is poked by it (see fx_poke()); while a grey animation
 * plays the press is used up (1) so that it does not end the animation. */
int grey_key2()
{
	if (!grey_playing || mode != NORMAL)
		return 0;
	if (grey_fx)
		fx_poke();
	return 1;
}

static int grey_store_count()
{
	uint8_t h[8];

	EEPROM_READ(GREY_STORE_OFFS, h, sizeof(h));
	if (memcmp(h, "xgr1", 4))
		return 0;
	int n = h[4] | (h[5] << 8);
	return (n > 0 && n <= GREY_PIC_MAX) ? n : 0;
}

/* start the stored animation; 0 if there is none */
static int grey_play_start()
{
	const uint8_t *h = (const uint8_t *)FX_OFFS;
	int n = 1;

	int fx = !memcmp(h, "xfx1", 4)
			&& !fx_init(h + 8, MIN(h[4] | (h[5] << 8), FX_END - FX_OFFS - 8));
	if (!fx)
		n = grey_store_count();
	if (!n)
		return 0;
	stop_all_animation();
	grey_fx = fx; // after stop_all_animation(), which clears it
#ifdef BADGE_RADIO
	if (fx) {
		wall_set_scene(h + 8, h[4] | (h[5] << 8));
		fx_wall(wall.place, wall.count, wall.pitch);
	}
#endif
	// 16 ticks = 10 ms is the shortest a scene may ask for
	fx_ticks = (fx && h[10] >= 16) ? h[10] : FX_FRAME_TICKS;
	grey_n = n;
	grey_i = 0;
	grey_playing = 1;
	tmos_set_event(common_taskid, GREY_NEXT);
	return 1;
}

#ifndef GREY_FINE
/* Levels (row by row) into the bit planes the display interrupt shows.
 * From RAM: in the flash this loop took about as long as drawing a
 * picture (found 2026-12-29: 8 ms of drawing, but 16 ms from picture to
 * picture). */
__HIGH_CODE
__attribute__((noinline, optimize("O2", "no-tree-loop-distribute-patterns")))
static void grey_pack(const uint8_t *lv, volatile uint16_t (*dst)[LED_COLS])
{
	for (int c = 0; c < LED_COLS; c++) {
		uint32_t p0 = 0, p1 = 0, p2 = 0, p3 = 0;
		const uint8_t *q = lv + c;
		for (int row = 0; row < LED_ROWS; row++) {
			uint32_t l = grey_lut[*q];
			q += FX_W;
			p0 |= (l & 1) << row;
			p1 |= ((l >> 1) & 1) << row;
			p2 |= ((l >> 2) & 1) << row;
			p3 |= ((l >> 3) & 1) << row;
		}
		dst[0][c] = p0;
		dst[1][c] = p1;
		dst[2][c] = p2;
		dst[3][c] = p3;
	}
}
#endif

static uint16_t fx_pics;   // pictures drawn, and the longest one, in ticks of 625 us,
static uint8_t fx_slowest; // since the PC last asked (tools/fxspeed.py)

static void grey_play_step()
{
	static uint8_t pic[GREY_PIC_SIZE];
	int back = !grey_front;

	/* An upload starts in the USB interrupt and may stop the scene while a
	 * picture of it is being drawn: then nothing more may be read from it
	 * (it went on, drew from half written steps and hung, 2026-12-29). */
	if (!grey_playing)
		return;

	if (grey_fx) {
		static uint8_t lv[FX_W * FX_H];
		uint32_t now = TMOS_GetSystemClock(); // ticks of 625 us

		/* draw into the buffer that is neither on show nor waiting. The
		 * waiting one is read first: if the display takes it over in
		 * between, both readings name the same buffer and all is well. */
		uint8_t waiting = grey_swap, shown = grey_front;
		back = 0;
		while (back == shown || back + 1 == waiting)
			back++;

#ifdef BADGE_RADIO
		if (wall.count > 1) // all badges of a wall draw for the same moment
			fx_frame(wall_time(now / 8 * 5 + (now % 8) * 5 / 8), lv);
		else if (!peers_draw(now / 8 * 5, lv)) // a greeting comes before the scene
#endif
			fx_frame(now / 8 * 5, lv);

		if (!grey_playing)
			return;
#ifdef GREY_FINE
		led_fine_pack(lv, fx_fine ? fine_lut : grey_lut, &fine_fb[back]);
#else
		grey_pack(lv, grey_fb[back]);
#endif
		if (grey_on) {
			grey_swap = back + 1; // taken over by the display interrupt
		} else {
			grey_swap = 0;
			grey_front = back;
			grey_on = 1;
		}
		/* the next picture is due fx_ticks after this one began, not
		 * after it was finished (measured 2026-12-29: 11 ms of drawing on
		 * top of the 25 ms gave 23 pictures a second) */
		uint32_t used = TMOS_GetSystemClock() - now;
		fx_pics++;
		if (used > fx_slowest)
			fx_slowest = used > 255 ? 255 : used;
		tmos_start_task(common_taskid, GREY_NEXT,
				used + 2 >= fx_ticks ? 2 : fx_ticks - used);
		return;
	}
	EEPROM_READ(GREY_STORE_OFFS + 8 + grey_i * GREY_PIC_SIZE, pic, sizeof(pic));
	grey_unpack(back, 0, LED_COLS / 2, pic + 1);
#ifdef GREY_FINE
	led_fine_pack(still_lv, grey_lut, &fine_fb[back]);
#endif
	grey_front = back;
	grey_on = 1;
	if (++grey_i >= grey_n)
		grey_i = 0;
	// 20 ms = 32 system ticks of 625 us
	tmos_start_task(common_taskid, GREY_NEXT, (pic[0] ? pic[0] : 1) * 32);
}

#define GREY_S_BEGIN (0)
#define GREY_S_DATA  (1)
#define GREY_S_END   (2)
#define GREY_S_ERASE (3)
#define GREY_R_BEGIN (4)
#define GREY_R_DATA  (5)
#define GREY_R_END   (6)
#define GREY_R_ERASE (7)
#define FX_R_BEGIN   (8)  // the same four for the effects engine's scene;
#define FX_R_DATA    (9)  // its "end" carries the scene's length
#define FX_R_END     (10)
#define FX_R_ERASE   (11)

/* Copy a checked image from the waiting area over the running firmware and
 * restart. Runs from RAM with every interrupt off, and calls nothing that
 * lives in the flash. If the power fails in here the badge has no firmware
 * and needs the bootloader (KEY2 + short on C3) once more. */
__HIGH_CODE
__attribute__((noinline, noreturn, optimize("no-tree-loop-distribute-patterns",
		"no-delete-null-pointer-checks", "no-isolate-erroneous-paths-dereference")))
static void fw_apply(const volatile uint32_t *src, uint32_t len)
{
	static uint32_t page[64];

	for (uint32_t a = 0; a < len; a += GREY_ROM_BLOCK) {
		uint32_t n = len - a < GREY_ROM_BLOCK ? len - a : GREY_ROM_BLOCK;
		for (int try = 0; try < 4; try++) {
			FLASH_ROM_ERASE(a, GREY_ROM_BLOCK);
			for (uint32_t o = 0; o < n; o += sizeof(page)) {
				for (uint32_t i = 0; i < 64; i++)
					page[i] = src[(a + o) / 4 + i];
				FLASH_ROM_WRITE(a + o, page, sizeof(page));
			}
			uint32_t bad = 0;
			for (uint32_t i = 0; i < n / 4; i++)
				bad |= ((const volatile uint32_t *)a)[i] ^ src[a / 4 + i];
			if (!bad)
				break;
		}
	}
	SYS_ResetExecute();
	while (1)
		;
}

static uint32_t crc32_rom(const uint8_t *p, uint32_t n)
{
	uint32_t c = 0xffffffff;
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320 & -(c & 1));
	}
	return ~c;
}

/* Two areas of the code flash are written over USB or Bluetooth piece by
 * piece: the effects scene (store_grey ops 8..11) and, over USB only, a new
 * firmware image (magic "xupd", ops 0..3). op here: 0 begin, 1 data, 2 end,
 * 3 erase.
 *   begin
 *   data:  offset (24 bit), n, n bytes; offset and n are multiples of 4
 *   end:   scene: length (16 bit). Firmware: length (32 bit, a multiple of
 *          256), CRC-32 (32 bit); if both fit what was received, the image
 *          replaces the running firmware and the badge restarts.
 *   erase
 * Every address is checked against the area before the flash is touched.
 * Status: 0 done, 1 refused, 2 erase failed, 3 write failed, 4 read back
 * differs, 5 length or CRC of the image wrong, 6 not an image. */
static uint8_t rom_area_op(int upd, int op, uint8_t *params, uint16_t len)
{
	static uint32_t erased_upto; // 0: no upload in progress
	static uint32_t base, end;   // the area of that upload
	static uint32_t buf[14]; // the flash functions want an aligned source
	uint32_t my_base = upd ? UPD_OFFS : FX_OFFS;

	switch (op) {
	case 0:
	case 3:
		if (!upd && grey_playing)
			grey_off();
		base = my_base;
		end = upd ? UPD_END : FX_END;
		erased_upto = 0;
		if (FLASH_ROM_ERASE(base, GREY_ROM_BLOCK))
			return 2;
		if (op == 0)
			erased_upto = base + GREY_ROM_BLOCK;
		else if (!upd && mode == NORMAL) // show what is left
			grey_play_start();
		return 0;
	case 1: {
		if (len < 5 || !erased_upto || base != my_base)
			return 1;
		uint32_t addr = base + 8
				+ (params[1] | (params[2] << 8) | ((uint32_t)params[3] << 16));
		uint32_t n = params[4];
		if (5 + n > len || !n || n > sizeof(buf) || (n & 3) || (addr & 3)
				|| addr < base + 8 || addr + n > end
				|| addr + GREY_ROM_BLOCK < erased_upto)
			return 1;
		while (erased_upto < addr + n) {
			if (erased_upto + GREY_ROM_BLOCK > end
					|| FLASH_ROM_ERASE(erased_upto, GREY_ROM_BLOCK))
				return 2;
			erased_upto += GREY_ROM_BLOCK;
		}
		memcpy(buf, params + 5, n);
		if (FLASH_ROM_WRITE(addr, buf, n))
			return 3;
		return memcmp((const void *)addr, buf, n) ? 4 : 0;
	}
	case 2: {
		if (len < (upd ? 9 : 3) || !erased_upto || base != my_base)
			return 1;
		if (upd) {
			uint32_t n, crc;
			memcpy(&n, params + 1, 4);
			memcpy(&crc, params + 5, 4);
			if (n < 0x1000 || n > FX_OFFS || (n & 255)
					|| base + 8 + n > erased_upto
					|| crc32_rom((const uint8_t *)base + 8, n) != crc)
				return 5;
			// every image begins with a jump (jal) to its start code
			if ((*(const uint32_t *)(base + 8) & 0x7f) != 0x6f)
				return 6;
			erased_upto = 0;
			stop_all_animation();
			PFIC->IRER[0] = 0xffffffff;
			PFIC->IRER[1] = 0xffffffff;
			leds_releaseall();
#ifdef BADGE_RADIO
			radio_forget_crash();
#endif
			fw_apply((const volatile uint32_t *)(base + 8), n);
		}
		uint32_t n = params[1] | (params[2] << 8);
		if (!n || base + 8 + n > erased_upto)
			return 1;
		memcpy(buf, "xfx1", 4);
		buf[1] = n;
		erased_upto = 0;
		if (FLASH_ROM_WRITE(base, buf, 8))
			return 3;
		if (mode == NORMAL)
			grey_play_start();
		return 0;
	}
	}
	return 1;
}

/* A new firmware over USB (magic "xupd"; not reachable over Bluetooth,
 * where anybody in range could send it). The first byte is the op; with
 * bit 7 set the badge answers with a report "xupd", op, status. */
static uint8_t boot_reset; // R8_RESET_STATUS as main() found it
uint8_t fw_update_cmd(uint8_t *params, uint16_t len)
{
	static uint8_t r[64];

	if (len < 1)
		return 1;
	uint8_t st = (params[0] & 0x7f) <= 3 ?
			rom_area_op(1, params[0] & 0x7f, params, len) : 1;
	if (params[0] & 0x80) {
		memset(r, 0, sizeof(r));
		memcpy(r, "xupd", 4);
		r[4] = params[0] & 0x7f;
		r[5] = st;
		if (r[4] == 8) { /* probe: why the chip last started, and the pins.
			 * and what the scan of KEY1's pin has found. */
			uint32_t v;
			r[5] = 0;
			r[6] = boot_reset;
			v = R32_PA_PIN;  memcpy(r + 8, &v, 4);
			v = R32_PB_PIN;  memcpy(r + 12, &v, 4);
			v = R32_PA_DIR;  memcpy(r + 16, &v, 4);
			v = R32_PB_DIR;  memcpy(r + 20, &v, 4);
			r[7] = key1_line;  // 0 loose, 1 held low, 2 held high
			r[24] = key1_idle;
			r[25] = key1_kind;
			r[26] = key1_now;
			v = 0xffffffff;
			EEPROM_READ(KEY1_KIND_ADDR, &v, 1);
			r[27] = (uint8_t)v;
		}
		if (r[4] == 10) // as if KEY2 were pressed
			r[5] = !grey_key2();
		if (r[4] == 9) { // how fast the scene is drawn, since the last time asked
			uint32_t v = TMOS_GetSystemClock();
			r[5] = 0;
			memcpy(r + 8, &v, 4);
			memcpy(r + 12, &fx_pics, 2);
			r[14] = fx_slowest;
			r[15] = fx_ticks;
			r[16] = fx_step();
			fx_pics = 0;
			fx_slowest = 0;
		}
		hiddev_fill_IN(r, sizeof(r));
	}
	return st;
}

/* Store a grey animation (next-gen BLE command 0x0a, USB magic "xgrs"):
 *   0                          begin: the old animation becomes invalid
 *   1, offset (16 bit), n, n bytes   data for the picture area, in rising order
 *   2, pictures (16 bit)       end: writes the header, the animation is valid
 *   3                          erase
 * Flash pages are erased as the data reaches them, so nothing blocks long. */
uint8_t store_grey(uint8_t *params, uint16_t len)
{
	static uint32_t erased_upto; // 0: no upload in progress

	if (len < 1)
		return -1;
	if (params[0] >= FX_R_BEGIN && params[0] <= FX_R_ERASE)
		return rom_area_op(0, params[0] - FX_R_BEGIN, params, len);
	if (params[0] >= GREY_R_BEGIN)
		return 1; // the big picture store is gone
	switch (params[0]) {
	case GREY_S_BEGIN:
	case GREY_S_ERASE:
		if (grey_playing)
			grey_off();
		if (EEPROM_ERASE(GREY_STORE_OFFS, EEPROM_PAGE_SIZE))
			return -2;
		erased_upto = params[0] == GREY_S_BEGIN ?
				GREY_STORE_OFFS + EEPROM_PAGE_SIZE : 0;
		return 0;
	case GREY_S_DATA: {
		if (len < 4 || !erased_upto)
			return -1;
		uint32_t addr = GREY_STORE_OFFS + 8 + (params[1] | (params[2] << 8));
		uint32_t n = params[3];
		if (4 + n > len || addr + n > GREY_STORE_END
				|| addr + EEPROM_PAGE_SIZE < erased_upto)
			return -1;
		while (erased_upto < addr + n) {
			if (EEPROM_ERASE(erased_upto, EEPROM_PAGE_SIZE))
				return -2;
			erased_upto += EEPROM_PAGE_SIZE;
		}
		return EEPROM_WRITE(addr, params + 4, n) ? -2 : 0;
	}
	case GREY_S_END: {
		if (len < 3 || !erased_upto)
			return -1;
		uint32_t n = params[1] | (params[2] << 8);
		if (!n || n > GREY_PIC_MAX
				|| GREY_STORE_OFFS + 8 + n * GREY_PIC_SIZE > erased_upto)
			return -1;
		uint8_t h[8] = { 'x', 'g', 'r', '1', n & 0xff, n >> 8, 0, 0 };
		erased_upto = 0;
		if (EEPROM_WRITE(GREY_STORE_OFFS, h, sizeof(h)))
			return -2;
		if (mode == NORMAL)
			grey_play_start();
		return 0;
	}
	}
	return -1;
}

#define GREY_F_COMMIT (0x01) // show the picture after this piece
#define GREY_F_LEAVE  (0x02) // back to normal operation
#define GREY_F_TEST   (0x04) // built-in gradient, dark (left) to full (right)
#define GREY_F_CLEAR  (0x08) // empty the picture before this piece

/* Grey picture, in pieces (same bytes over the next-gen BLE characteristic
 * and, behind the magic "xgry", over USB):
 *   params[0] flags, params[1] first column (even), params[2] number of
 *   column pairs, then 11 bytes per pair: 22 levels of 4 bits, high half of
 *   each byte first; column c top to bottom, then column c + 1.
 * Returns 0, or 0xff for a piece that does not fit. */
uint8_t stream_grey(uint8_t *params, uint16_t len)
{
	if (len < 1)
		return -1;
	uint8_t flags = params[0];

	if (flags & GREY_F_LEAVE) {
		grey_off();
		return 0;
	}

	int back = !grey_front;

	if (flags & GREY_F_CLEAR)
#ifdef GREY_FINE
		memset(still_lv, 0, sizeof(still_lv));
#else
		memset((void *)grey_fb[back], 0, sizeof(grey_fb[back]));
#endif

	if (flags & GREY_F_TEST) {
		for (int c = 0; c < LED_COLS; c++) {
			int lvl = c * GREY_LEVELS / LED_COLS;
#ifdef GREY_FINE
			for (int y = 0; y < LED_ROWS; y++)
				still_lv[y * LED_COLS + c] = lvl;
#else
			for (int p = 0; p < GREY_PLANES; p++)
				grey_fb[back][p][c] = ((lvl >> p) & 1) ? 0x7ff : 0;
#endif
		}
	} else if (len >= 3) {
		int col = params[1], pairs = params[2];
		if ((col & 1) || col + pairs * 2 > LED_COLS || 3 + pairs * 11 > len)
			return -1;
		grey_unpack(back, col, pairs, params + 3);
	}

	if (flags & GREY_F_COMMIT) {
		if (!grey_on || grey_playing) {
			stop_all_animation();
			streaming_enabled = 1;
		}
#ifdef GREY_FINE
		led_fine_pack(still_lv, grey_lut, &fine_fb[back]);
#endif
		grey_front = back;
		grey_on = 1;
#ifndef GREY_FINE
		/* the new back buffer starts as a copy, so a sender may update
		 * only part of the picture */
		memcpy((void *)grey_fb[!back], (void *)grey_fb[back], sizeof(grey_fb[back]));
#endif
	}
	return 0;
}

uint8_t stream_bitmap(uint8_t *params, uint16_t len)
{
	if (! streaming_enabled) {
		return -1;
	}

	tmos_memcpy(fb, params, min(LED_COLS * 2, len));
	return 0;
}

static void debug_init()
{
	GPIOA_SetBits(GPIO_Pin_9);
	GPIOA_ModeCfg(GPIO_Pin_8, GPIO_ModeIN_PU);
	GPIOA_ModeCfg(GPIO_Pin_9, GPIO_ModeOut_PP_5mA);
	UART1_DefInit();
	UART1_BaudRateCfg(921600);
}

static void disp_bat_stt(int bat_percent, int col, int row)
{
	if (bat_percent < 0) {
		xbm2fb(&batwarn_xbm, fb, col, row);
		return;
	}

	xbm2fb(&bat_xbm, fb, col, row);
	bat_percent /= 10;
	for (int i=1; i <= bat_percent; i++) {
		fb[col + i] = fb[col];
	}
}

static void fb_putchar(char c, int col, int row)
{
	for (int i=0; i < 6; i++) {
		if (col + i >= LED_COLS) break;
		fb[col + i] = (fb[col + i] & ~(0x7f << row))
				| (font5x7[c - ' '][i] << row);
	}
}

static void fb_puts(char *s, int len, int col, int row)
{
	while (*s && len--) {
		fb_putchar(*s, col, row);
		col += 6;
		s++;
	}
}

static void fb_putchar_small(char c, int col, int row)
{
    for (int i = 0; i < 4; i++) {
        if (col + i >= LED_COLS) break;
        fb[col + i] = (fb[col + i] & ~(0x1f << row)) | (font3x5[c - ' '][i] << row);
    }
}

static void fb_puts_small(char *s, int len, int col, int row)
{
    while (*s && len--) {
        fb_putchar_small(*s, col, row);
        col += 4;
        s++;
    }
}

static void disp_auth_code(uint16_t code)
{
	memset(fb, 0, sizeof(fb));
	char buf[5];
	buf[0] = '0' + (code / 1000) % 10;
	buf[1] = '0' + (code / 100)  % 10;
	buf[2] = '0' + (code / 10)   % 10;
	buf[3] = '0' + (code)        % 10;
	buf[4] = '\0';
	fb_puts(buf, 4, 8, 2);   // centered on 44-col display, row 2
}


// Clock submenu: 0 = Time, 1 = Stopwatch





// Games submenu: 0 = Snake, 1 = Flappy, 2 = Pong


static void disp_charging()
{
	int blink = 0;
	int rounds = 0;
	while (1) {
		btn_tick();
		/* upstream stays here for as long as the cell charges; we show it
		 * for 3 seconds, or until a key is down, and then start normally */
		if (++rounds > 6 || isPressed(KEY1) || isPressed(KEY2))
			return;
		int percent = batt_raw2percent(batt_raw());

		if (charging_status()) {
			disp_bat_stt(blink ? percent : 0, 2, 2);
			if (ani_xbm_next_frame(&fabm_xbm, fb, 16, 0) == 0) {
				fb_puts(VERSION_ABBR, sizeof(VERSION_ABBR), 16, 2);
				fb_putchar(' ', 40, 2);
			}
			blink = !blink;
			DelayMs(500);
		} else {
			disp_bat_stt(percent, 7, 2);
			DelayMs(500);
			return;
		}
	}
}

void clean_bmlist()
{
	bm_t *curr_bm = bmlist_current();
	while (curr_bm->next != curr_bm)
		bmlist_drop(curr_bm->next);
}

void reload_bmlist()
{
	clean_bmlist();
	load_bmlist();
}


/* There is no menu any more (2026-12-29). The keys:
 *   KEY1 short  brightness, four steps
 *   KEY1 long   nothing (Bluetooth was taken out 2026-12-29)
 *   KEY2 short  next message, when 1-bit messages play; pokes a scene, if it
 *               has steps for that
 *   KEY2 long   off; KEY1 wakes the badge */
static void power_off()
{
	stop_all_animation();
	mode = POWER_OFF;
	bright_save();
#ifdef BADGE_RADIO
	radio_forget_crash();
#endif
	poweroff();
}

static void mode_setup_normal()
{
	btn_onOnePress(KEY1, NULL);
	btn_onOnePress(KEY2, bm_transition);
	btn_onLongPress(KEY1, NULL);
	btn_onLongPress(KEY2, power_off);
	reload_bmlist();
	if (!grey_play_start()) // a scene or stored pictures come first
		start_normal_animation();
}

static void back_to_normal()
{
	stop_all_animation();
	mode = NORMAL;
	mode_setup_normal();
}

void handle_after_rx()
{
    if (badge_cfg.reset_rx) {
        SYS_ResetExecute();
    } else {
        stop_all_animation();
        tmos_start_task(common_taskid, BLE_OFF_DONE, 100000 / 625); // then show what came
    }
}

int main()
{
	boot_reset = R8_RESET_STATUS;
	SetSysClock(CLK_SOURCE_PLL_60MHz);
	
	debug_init();
	PRINT("\nDebug console is on UART%d\n", DEBUG);

	/* which build this is, readable on USB as the device's release number */
	static const char build_mark[] = "XBLD:" __DATE__ " " __TIME__;
	extern USB_DEV_DESCR dev_desc;
	dev_desc.bcdDevice = crc32_rom((const uint8_t *)build_mark,
			sizeof(build_mark) - 1) & 0xffff;

	cdc_onWrite(legacy_usb_rx);
	hiddev_onWrite(legacy_usb_rx);
	usb_start();

	led_init();
	TMR0_TimerInit(LED_TICK);
	TMR0_ITCfg(ENABLE, TMR0_3_IT_CYC_END);
	PFIC_EnableIRQ(TMR0_IRQn);

	bmlist_init(LED_COLS * 4);

	btn_init();

	power_init();
	disp_charging();
	cfg_init();
	bright_load();
	xbm_t spl = {
		.bits = &(badge_cfg.splash_bm_bits),
		.w = badge_cfg.splash_bm_w,
		.h = badge_cfg.splash_bm_h,
		.fh = badge_cfg.splash_bm_fh,
	};
	play_splash(&spl, 0, 0, badge_cfg.splash_speedT);

	load_bmlist();

	sched_init();

	spawn_tasks();
	btn_init_task();
#ifdef BADGE_RADIO
	radio_init();
#endif
#if HW_KEY_COUNT == 4
	auxbtn_init_task();
#endif
	stop_all_animation();

	mode = NORMAL;
	mode_setup_normal();
	while (1) {
		TMOS_SystemProcess();
	}
}

__INTERRUPT
__HIGH_CODE
void TMR0_IRQHandler(void)
{
	static int i;
	static uint8_t grey_timer;
#ifndef GREY_FINE
	static uint8_t gcol, gphase;
#endif
	int state;

	if (TMR0_GetITFlag(TMR0_3_IT_CYC_END)) {
#ifdef GREY_FINE
		if (grey_on) {
			int fresh = !grey_timer;
			grey_timer = 1;
			if (led_fine_step(&fine_fb[grey_front], fresh) && grey_swap) {
				grey_front = grey_swap - 1; // a new picture for the next sweep
				grey_swap = 0;
			}
			TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
			return;
		}
#else
		if (grey_on) {
			/* Bit planes: plane n is lit for GREY_UNIT << n. The timer is
			 * restarted just before each write, so every plane lasts from
			 * one write to the next. The shortest plane is waited out
			 * right here: an interrupt that came late would otherwise
			 * stretch it by a large part of its length. */
			const volatile uint16_t (*pl)[LED_COLS] = grey_fb[grey_front];
			int c = gcol * 2;

			grey_timer = 1;
			switch (gphase) {
			case 0:
				TMR0_RESTART(0x3ffffff);
				led_write2dcol(gcol, pl[0][c], pl[0][c + 1]);
				while (R32_TMR0_COUNT < GREY_UNIT)
					;
				TMR0_RESTART(GREY_UNIT * 2);
				led_write2dcol(gcol, pl[1][c], pl[1][c + 1]);
				gphase = 1;
				break;
			case 1:
				TMR0_RESTART(GREY_UNIT * 4);
				led_write2dcol(gcol, pl[2][c], pl[2][c + 1]);
				gphase = 2;
				break;
			default:
				TMR0_RESTART(GREY_UNIT * 8);
				led_write2dcol(gcol, pl[3][c], pl[3][c + 1]);
				gphase = 0;
				if (++gcol >= LED_COLS / 2) {
					gcol = 0;
					if (grey_swap) { // a new picture for the next sweep
						grey_front = grey_swap - 1;
						grey_swap = 0;
					}
				}
				break;
			}
			TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
			return;
		}
#endif
		if (grey_timer) { // back from grey: the fixed 4 kHz tick again
			grey_timer = 0;
#ifndef GREY_FINE
			gcol = gphase = 0;
#endif
			i = 0;
			TMR0_RESTART(LED_TICK);
		}

		i++;
		state = i&3;

		if (state == 0) {
			if ((i >> 1) >= LED_COLS)
				i = 0;
			led_write2dcol(i >> 2, fb[i >> 1], fb[(i >> 1) + 1]);
		}
		else if (state > (badge_cfg.led_brightness&3))
			leds_releaseall();

		TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
	}
}
