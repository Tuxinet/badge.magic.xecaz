#include "CH58x_common.h"
#include "CH58x_sys.h"
#include "CH58xBLE_LIB.h"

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
#include "game.h"
#include "flappy.h"
#include "pong.h"

#include "power.h"
#include "data.h"
#include "config.h"
#include "debug.h"

#include "ble/setup.h"
#include "ble/profile.h"

#include "usb/usb.h"
#include "legacyctrl.h"
#include "fx.h"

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

static int menu_cursor=0;
#define MENU_ITEMS_COUNT 6
static const char *menu_labels[] = {
	"ANIMATION",
	"BT-PAIRING",
	"CLOCK MODE",
	"GAMES",
	"SECURITY",
	"OFF"
};
#define MENU_IDX_ANIMATION 0
#define MENU_IDX_BLE       1
#define MENU_IDX_CLOCK     2
#define MENU_IDX_GAMES     3
#define MENU_IDX_SECURITY  4
#define MENU_IDX_OFF       5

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
#define GREY_ROM_OFFS       (0x38000)
#define GREY_ROM_END        (0x70000)
#define GREY_ROM_BLOCK      (4096)
#define GREY_ROM_MAX        ((GREY_ROM_END - GREY_ROM_OFFS - 8) / GREY_PIC_SIZE)
/* Below it, the scene for the effects engine (fx.c): "xfx1", length (16 bit),
 * two zero bytes, then the scene. tools/build-fw.sh keeps the firmware below. */
#define FX_OFFS             (0x34000)
#define FX_END              (0x38000)
#define FX_FRAME_TICKS      (40) // 25 ms: 40 pictures a second

typedef enum {
    SW_STOPPED,
    SW_RUNNING,
} sw_state_t;

static sw_state_t sw_state = SW_STOPPED;
static uint32_t sw_centiseconds = 0;

static tmosTaskID common_taskid = INVALID_TASK_ID ;

volatile uint16_t fb[LED_COLS] = {0};

/* Grey picture: two buffers of GREY_PLANES bit planes. The display shows
 * grey_fb[grey_front] while grey_on is set; the other one is filled by
 * stream_grey() and swapped in on commit, so a half-received picture never
 * shows. While grey_on is 0 the display works exactly as before, from fb[]. */
/* The third buffer is for the effects engine only: one on show, one waiting
 * for the display's next sweep, one to draw the next picture into. */
volatile uint16_t grey_fb[3][GREY_PLANES][LED_COLS];
volatile uint8_t grey_front, grey_on;
static uint8_t grey_playing; // the stored animation is running
static uint16_t grey_n, grey_i;
static uint8_t grey_rom; // the animation playing is the one in the code flash
static uint8_t grey_fx;  // what is playing is drawn by the effects engine
static uint8_t grey_skip; // KEY2: 1 = pass over the scene, 2 = and the stored pictures
static uint8_t fx_ticks;  // time per picture of the scene playing, in system ticks
/* The engine's finished picture waits here (buffer number + 1) until the
 * display starts its next sweep, so no sweep shows half of two pictures. */
volatile uint8_t grey_swap;
/* How fast the engine draws, shown on the display while fx_stats is set
 * (KEY1 switches it): pictures in the last full second, and the longest
 * drawing time of that second in ms. */
static uint8_t fx_stats, fx_fps, fx_ms_max;
volatile int mode, is_play_sequentially = 1;
static int clock_active = 0;

__HIGH_CODE

static void mode_setup_normal();

#define LED_TICK ((FREQ_SYS / 2000) / 2) // 4 kHz
// same three writes as TMR0_TimerInit(): new period, counting from 0
#define TMR0_RESTART(end) do { \
		R32_TMR0_CNT_END = (end); \
		R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR; \
		R8_TMR0_CTRL_MOD = RB_TMR_COUNT_EN; \
	} while (0)
static void disp_clock();
static void disp_menu();
static void grey_play_step();
static int grey_play_start();
static void menu_up();
static void menu_down();
static void enter_clock_submenu();
static void disp_stopwatch();
void return_to_menu();
static void enter_games_submenu(void);
static void enter_security_submenu();
static void bt_pairing_bypass();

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

	if(events & SYS_EVENT_MSG) {
		uint8 *pMsg = tmos_msg_receive(common_taskid);
		if(pMsg != NULL)
		{
			tmos_msg_deallocate(pMsg);
		}
		return (events ^ SYS_EVENT_MSG);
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

	if (events & BLE_NEXT_STEP) {
		ani_xbm_next_frame(&bluetooth, fb, 10, 0);

		return events ^ BLE_NEXT_STEP;
	}
	
	if (events & CLOCK_TICK) {
		disp_clock();
		return events ^ CLOCK_TICK;
	}

	if (events & STOPWATCH_TICK) {
		sw_centiseconds++;
		disp_stopwatch();
		return events ^ STOPWATCH_TICK;
	}

	if (events & BLE_OFF_DONE) {
		ble_disable_advertise();
		return_to_menu();
		return events ^ BLE_OFF_DONE;
	}

	return 0;
}

void ble_setup()
{
	ble_hardwareInit();
	tmos_clockInit();

	peripheral_init();

	if (! badge_cfg.ble_always_on) {
		ble_disable_advertise();
	}

	devInfo_registerService();
	legacy_registerService();
	batt_registerService();
	ng_registerService();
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

static void start_ble_animation()
{
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_stop_task(common_taskid, ANI_MARQUE);
	tmos_stop_task(common_taskid, ANI_FLASH);
	memset(fb, 0, sizeof(fb));

	tmos_start_reload_task(common_taskid, BLE_NEXT_STEP, 500000 / 625);
}

static void start_normal_animation()
{
	tmos_start_reload_task(common_taskid, ANI_MARQUE, ANI_MARQUE_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, ANI_FLASH, ANI_FLASH_SPEED_T / 625);
	tmos_start_task(common_taskid, ANI_NEXT_STEP, 500000 / 625);
	tmos_stop_task(common_taskid, BLE_NEXT_STEP);
}

static void resume_from_streaming()
{
	if (badge_cfg.ble_always_on) {
		start_normal_animation();
	} else {
		start_ble_animation();
	}
}

static void stop_all_animation()
{
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_stop_task(common_taskid, ANI_MARQUE);
	tmos_stop_task(common_taskid, ANI_FLASH);
	tmos_stop_task(common_taskid, BLE_NEXT_STEP);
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

/* KEY1 pressed: while the effects engine draws, it switches the speed
 * readout on and off and the press is used up (1). */
int grey_key1()
{
	if (!grey_playing || !grey_fx)
		return 0;
	fx_stats = !fx_stats;
	return 1;
}

/* KEY2 pressed while a grey animation plays: go on to the next thing there
 * is to show, in a circle: scene, stored pictures, messages. Returns 0 only
 * when messages are next; the caller then leaves the grey display. */
int grey_key2()
{
	if (!grey_playing || mode != NORMAL)
		return 0;
	grey_skip = grey_fx ? 1 : 2;
	if (grey_play_start())
		return 1;
	grey_skip = 0;
	data_legacy_t header;
	data_get_header(&header);
	if (!memcmp(header.header, "wang", 5))
		return 0;
	grey_play_start(); // nothing else is stored: stay with what there is
	return 1;
}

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
	else if (mode == DOWNLOAD)
		start_ble_animation();
	else if (mode == MENU)
		disp_menu();
}

/* levels packed 4 bits each (high half of a byte first), column by column,
 * top to bottom -> bit planes of grey_fb[buf] */
static void grey_unpack(int buf, int col, int pairs, const uint8_t *d)
{
	for (int n = 0; n < pairs * 2 * LED_ROWS; n++) {
		int lvl = (n & 1) ? (d[n >> 1] & 0x0f) : (d[n >> 1] >> 4);
		int c = col + n / LED_ROWS, row = n % LED_ROWS;
		for (int p = 0; p < GREY_PLANES; p++) {
			uint16_t v = grey_fb[buf][p][c] & ~(1 << row);
			grey_fb[buf][p][c] = v | (((lvl >> p) & 1) << row);
		}
	}
}

/* number of pictures of a complete stored animation, or 0 */
static int grey_store_count()
{
	uint8_t h[8];
	int n;

	// the code flash is readable like memory
	memcpy(h, (const void *)GREY_ROM_OFFS, sizeof(h));
	n = h[4] | (h[5] << 8);
	grey_rom = !memcmp(h, "xgr1", 4) && n > 0 && n <= GREY_ROM_MAX;
	if (grey_rom)
		return n;

	EEPROM_READ(GREY_STORE_OFFS, h, sizeof(h));
	if (memcmp(h, "xgr1", 4))
		return 0;
	n = h[4] | (h[5] << 8);
	return (n > 0 && n <= GREY_PIC_MAX) ? n : 0;
}

/* start the stored animation; 0 if there is none */
static int grey_play_start()
{
	const uint8_t *h = (const uint8_t *)FX_OFFS;
	int n = 1;

	int fx = grey_skip < 1 && !memcmp(h, "xfx1", 4)
			&& !fx_init(h + 8, MIN(h[4] | (h[5] << 8), FX_END - FX_OFFS - 8));
	if (!fx)
		n = grey_skip < 2 ? grey_store_count() : 0;
	if (!n)
		return 0;
	stop_all_animation();
	grey_fx = fx; // after stop_all_animation(), which clears it
	// 16 ticks = 10 ms is the shortest a scene may ask for
	fx_ticks = (fx && h[10] >= 16) ? h[10] : FX_FRAME_TICKS;
	grey_n = n;
	grey_i = 0;
	grey_playing = 1;
	tmos_set_event(common_taskid, GREY_NEXT);
	return 1;
}

static void grey_play_step()
{
	static uint8_t pic[GREY_PIC_SIZE];
	int back = !grey_front;

	if (grey_fx) {
		static uint8_t lv[FX_W * FX_H];
		static uint32_t sec_start, frames, worst;
		uint32_t now = TMOS_GetSystemClock(); // ticks of 625 us

		/* draw into the buffer that is neither on show nor waiting. The
		 * waiting one is read first: if the display takes it over in
		 * between, both readings name the same buffer and all is well. */
		uint8_t waiting = grey_swap, shown = grey_front;
		back = 0;
		while (back == shown || back + 1 == waiting)
			back++;
		uint32_t c0 = R32_RTC_CNT_32K;        // 1/32768 s

		fx_frame(now / 8 * 5, lv);

		uint32_t took = (R32_RTC_CNT_32K - c0) & 0xffff;
		if (took > worst)
			worst = took;
		frames++;
		if (now - sec_start >= 1600) {
			fx_fps = frames > 99 ? 99 : frames;
			fx_ms_max = worst > 3200 ? 99 : (worst * 1000 + 16384) / 32768;
			frames = worst = 0;
			sec_start = now;
		}
		if (fx_stats) { // "FF MM" in the small font, on a dark strip
			char txt[5] = { '0' + fx_fps / 10, '0' + fx_fps % 10, ' ',
					'0' + fx_ms_max / 10, '0' + fx_ms_max % 10 };
			for (int row = 0; row < 7; row++)
				memset(lv + row * FX_W, 0, 21);
			for (int k = 0; k < 5; k++)
				for (int i = 0; i < 4; i++)
					for (int row = 0; row < 5; row++)
						if ((font3x5[txt[k] - ' '][i] >> row) & 1)
							lv[(row + 1) * FX_W + 1 + k * 4 + i] = 15;
		}
		for (int c = 0; c < LED_COLS; c++) {
			uint16_t pl[GREY_PLANES] = {0};
			for (int row = 0; row < LED_ROWS; row++) {
				int l = lv[row * FX_W + c];
				for (int p = 0; p < GREY_PLANES; p++)
					pl[p] |= ((l >> p) & 1) << row;
			}
			for (int p = 0; p < GREY_PLANES; p++)
				grey_fb[back][p][c] = pl[p];
		}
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
		tmos_start_task(common_taskid, GREY_NEXT,
				used + 2 >= fx_ticks ? 2 : fx_ticks - used);
		return;
	}
	if (grey_rom)
		memcpy(pic, (const void *)(GREY_ROM_OFFS + 8 + grey_i * GREY_PIC_SIZE),
				sizeof(pic));
	else
		EEPROM_READ(GREY_STORE_OFFS + 8 + grey_i * GREY_PIC_SIZE, pic, sizeof(pic));
	grey_unpack(back, 0, LED_COLS / 2, pic + 1);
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

/* The same for the big store in the code flash (room for GREY_ROM_MAX
 * pictures), ops 4..7:
 *   4                          begin
 *   5, offset (24 bit), n, n bytes   data; offset and n are multiples of 4
 *   6, pictures (16 bit)       end
 *   7                          erase
 * Every address is checked against GREY_ROM_OFFS..GREY_ROM_END before the
 * flash is touched: the firmware itself lives below. Each of these ops is
 * answered over USB with a report "xgrs", op, status (0 = done). */
static uint8_t store_grey_rom(uint8_t *params, uint16_t len)
{
	static uint32_t erased_upto; // 0: no upload in progress
	static uint32_t base, end;   // the area of that upload
	static uint32_t buf[14]; // the flash functions want an aligned source
	int fx = params[0] >= FX_R_BEGIN;
	int op = fx ? params[0] - 4 : params[0];

	switch (op) {
	case GREY_R_BEGIN:
	case GREY_R_ERASE:
		if (grey_playing)
			grey_off();
		base = fx ? FX_OFFS : GREY_ROM_OFFS;
		end = fx ? FX_END : GREY_ROM_END;
		erased_upto = 0;
		if (FLASH_ROM_ERASE(base, GREY_ROM_BLOCK))
			return 2;
		if (op == GREY_R_BEGIN)
			erased_upto = base + GREY_ROM_BLOCK;
		else if (mode == NORMAL) // show what is left: stored pictures, if any
			grey_play_start();
		return 0;
	case GREY_R_DATA: {
		if (len < 5 || !erased_upto || base != (fx ? FX_OFFS : GREY_ROM_OFFS))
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
	case GREY_R_END: {
		if (len < 3 || !erased_upto || base != (fx ? FX_OFFS : GREY_ROM_OFFS))
			return 1;
		// pictures: how many; scene: its length in bytes
		uint32_t n = params[1] | (params[2] << 8);
		uint32_t bytes = fx ? n : n * GREY_PIC_SIZE;
		if (!n || (!fx && n > GREY_ROM_MAX) || base + 8 + bytes > erased_upto)
			return 1;
		memcpy(buf, fx ? "xfx1" : "xgr1", 4);
		buf[1] = n;
		erased_upto = 0;
		if (FLASH_ROM_WRITE(base, buf, 8))
			return 3;
		grey_skip = 0;
		if (mode == NORMAL)
			grey_play_start();
		return 0;
	}
	}
	return 1;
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
	if (params[0] >= GREY_R_BEGIN && params[0] <= FX_R_ERASE) {
		static uint8_t r[64];
		memset(r, 0, sizeof(r));
		memcpy(r, "xgrs", 4);
		r[4] = params[0];
		r[5] = store_grey_rom(params, len);
		hiddev_fill_IN(r, sizeof(r));
		return r[5];
	}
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
		memset((void *)grey_fb[back], 0, sizeof(grey_fb[back]));

	if (flags & GREY_F_TEST) {
		for (int c = 0; c < LED_COLS; c++) {
			int lvl = c * GREY_LEVELS / LED_COLS;
			for (int p = 0; p < GREY_PLANES; p++)
				grey_fb[back][p][c] = ((lvl >> p) & 1) ? 0x7ff : 0;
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
		grey_front = back;
		grey_on = 1;
		/* the new back buffer starts as a copy, so a sender may update
		 * only part of the picture */
		memcpy((void *)grey_fb[!back], (void *)grey_fb[back], sizeof(grey_fb[back]));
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

static void disp_clock()
{
    uint16_t year, month, day, hour, minute, second;
    RTC_GetTime(&year, &month, &day, &hour, &minute, &second);
    memset(fb, 0, sizeof(fb));

    char buf[6];
    buf[0] = '0' + hour / 10;
    buf[1] = '0' + hour % 10;
    buf[2] = ':';
    buf[3] = '0' + minute / 10;
    buf[4] = '0' + minute % 10;
    buf[5] = '\0';

    fb_puts(buf, 5, 2, 2);
}

static void disp_menu()
{
    memset(fb, 0, sizeof(fb));

    int page = menu_cursor / 2;
    int item0 = page * 2;
    int item1 = page * 2 + 1;

    // top item
    if (menu_cursor == item0)
        fb_putchar_small('>', 0, 0);
    fb_puts_small((char *)menu_labels[item0],
                  strlen(menu_labels[item0]), 4, 0);

    // bottom item
    if (item1 < MENU_ITEMS_COUNT) {
        if (menu_cursor == item1)
            fb_putchar_small('>', 0, 6);
        fb_puts_small((char *)menu_labels[item1],
                      strlen(menu_labels[item1]), 4, 6);
    }
}

static void menu_up(){
	menu_cursor--;
    if (menu_cursor < 0) menu_cursor = MENU_ITEMS_COUNT - 1;
    disp_menu();
}

static void menu_down(){
	menu_cursor++;
	if(menu_cursor > MENU_ITEMS_COUNT - 1) menu_cursor = 0;
	disp_menu();
}

static void menu_select(){
    switch (menu_cursor) {
        case MENU_IDX_ANIMATION:
            mode = NORMAL;
            btn_onOnePress(KEY1, NULL);
            btn_onOnePress(KEY2, bm_transition);
            mode_setup_normal();
            break;
        case MENU_IDX_BLE:
			mode = DOWNLOAD;
			btn_onOnePress(KEY2, NULL);
			btn_onLongPress(KEY1, NULL);
			btn_onLongPress(KEY2, return_to_menu);
			if (badge_cfg.ble_security) {
				uint16_t auth_code = tmos_rand() % 10000;
				legacy_set_auth_code(auth_code);
				ble_enable_advertise();
		#if HW_KEY_COUNT == 4
				auxbtn_onOnePress(KEY4, bt_pairing_bypass);
		#else
				btn_onLongPress(KEY1, bt_pairing_bypass);
		#endif
				disp_auth_code(auth_code);
			} else {
				ble_enable_advertise();
				start_ble_animation();
		#if HW_KEY_COUNT == 4
				auxbtn_onOnePress(KEY4, return_to_menu);
		#else
				btn_onLongPress(KEY1, return_to_menu);
		#endif
			}
			break;
        case MENU_IDX_CLOCK:
            enter_clock_submenu();
            break;
        case MENU_IDX_GAMES:
            enter_games_submenu();
            break;
        case MENU_IDX_SECURITY:
            enter_security_submenu();
            break;
        case MENU_IDX_OFF:
            mode = POWER_OFF;
            poweroff();
            break;
    }
}

static void disp_stopwatch()
{
    uint32_t cs = sw_centiseconds;
    uint32_t minutes = cs / 6000;
    uint32_t seconds = (cs % 6000) / 100;
    uint32_t centis  = cs % 100;

    char buf[8];
    buf[0] = '0' + minutes % 10;  // M:SS:cs - to be able to fit it on the badge at the usual font size 5x7
    buf[1] = ':';
    buf[2] = '0' + seconds / 10;
    buf[3] = '0' + seconds % 10;
    buf[4] = ':';
    buf[5] = '0' + centis / 10;
    buf[6] = '0' + centis % 10;
    buf[7] = '\0';

    memset(fb, 0, sizeof(fb));
    fb_puts(buf, 7, 2, 2);  
}

static void sw_startstop()
{
    if (sw_state == SW_STOPPED) {
        sw_state = SW_RUNNING;
        tmos_start_reload_task(common_taskid, STOPWATCH_TICK, 10000 / 625);
    } else {
        sw_state = SW_STOPPED;
        tmos_stop_task(common_taskid, STOPWATCH_TICK);
    }
}

static void sw_reset()
{
    sw_centiseconds = 0;
    disp_stopwatch();
}

static void sw_back()
{
    sw_state = SW_STOPPED;
    tmos_stop_task(common_taskid, STOPWATCH_TICK);
    enter_clock_submenu();
}

// Clock submenu: 0 = Time, 1 = Stopwatch
static int clock_submenu_sel = 0;

static void disp_clock_submenu()
{
    memset(fb, 0, sizeof(fb));
    if (clock_submenu_sel == 0)
        fb_putchar_small('>', 0, 0);
    else
        fb_putchar_small('>', 0, 6);

    fb_puts_small("TIME", 4, 4, 0);
    fb_puts_small("STOPWATCH", 9, 4, 6);
}

static void clock_submenu_nav()
{
    clock_submenu_sel ^= 1;
    disp_clock_submenu();
}

static void clock_submenu_select()
{
    if (clock_submenu_sel == 0) {
        // Enter Time mode
        clock_active = 1;
        tmos_start_reload_task(common_taskid, CLOCK_TICK, 1000000 / 625);
        btn_onOnePress(KEY1, NULL);
        btn_onOnePress(KEY2, NULL);
		btn_onLongPress(KEY1, NULL);
        btn_onLongPress(KEY2, enter_clock_submenu);
    } else {
        // Enter Stopwatch mode
        sw_state = SW_STOPPED;
        sw_centiseconds = 0;
        disp_stopwatch();
        btn_onOnePress(KEY1, sw_startstop);
        btn_onOnePress(KEY2, sw_reset);
		btn_onLongPress(KEY1, NULL);
        btn_onLongPress(KEY2, sw_back);
    }
}

static int security_submenu_sel = 0;  // 0 = ENABLE, 1 = DISABLE 

static void disp_security_submenu()
{
    memset(fb, 0, sizeof(fb));
    if (security_submenu_sel == 0)
        fb_putchar_small('>', 0, 0);
    else
        fb_putchar_small('>', 0, 6);

    fb_puts_small("ENABLE", 6, 4, 0);
    fb_puts_small("DISABLE", 7, 4, 6);
}

static void security_submenu_nav()
{
    security_submenu_sel ^= 1;
    disp_security_submenu();
}

static void security_submenu_select()
{
    badge_cfg.ble_security = (security_submenu_sel == 0) ? 1 : 0;
    cfg_writeflash_def(&badge_cfg);
    return_to_menu();
}

static void bt_pairing_bypass()
{
    legacy_bypass_auth();       // skip auth for this session
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY4, return_to_menu);  // restore KEY4 to normal
#else
    btn_onLongPress(KEY1, return_to_menu);    // restore KEY1 long-press to normal
#endif
    start_ble_animation();      // drop PIN display, show BT animation
}

static void enter_security_submenu()
{
    stop_all_animation();
    // cursor starts on current state
    security_submenu_sel = badge_cfg.ble_security ? 0 : 1;
    btn_onOnePress(KEY1, security_submenu_nav);   // navigate up/down
    btn_onOnePress(KEY2, security_submenu_nav);   // navigate up/down
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, security_submenu_select);  // confirm
    auxbtn_onOnePress(KEY4, return_to_menu);           // cancel
#else
    btn_onLongPress(KEY1, security_submenu_select);    // confirm
    btn_onLongPress(KEY2, return_to_menu);              // cancel
#endif
    disp_security_submenu();
}

static void enter_clock_submenu()
{
    clock_active = 0;
    tmos_stop_task(common_taskid, CLOCK_TICK);
    stop_all_animation();
    clock_submenu_sel = 0;

    btn_onOnePress(KEY1, clock_submenu_nav);
    btn_onOnePress(KEY2, clock_submenu_nav);
#if HW_KEY_COUNT == 4
	btn_onLongPress(KEY1, NULL);
    btn_onLongPress(KEY2, NULL);
    auxbtn_onOnePress(KEY3, clock_submenu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, clock_submenu_select);
    btn_onLongPress(KEY2, return_to_menu);
#endif

    disp_clock_submenu();
}

// Games submenu: 0 = Snake, 1 = Flappy, 2 = Pong
#define GAMES_COUNT 3
static int games_submenu_sel = 0;

static void disp_games_submenu(void)
{
    memset(fb, 0, sizeof(fb));
    static const char *labels[] = { "SNAKE", "FLAPPY", "PONG" };

    int page  = games_submenu_sel / 2;
    int item0 = page * 2;
    int item1 = page * 2 + 1;

    if (games_submenu_sel == item0)
        fb_putchar_small('>', 0, 0);
    fb_puts_small((char *)labels[item0], strlen(labels[item0]), 4, 0);

    if (item1 < GAMES_COUNT) {
        if (games_submenu_sel == item1)
            fb_putchar_small('>', 0, 6);
        fb_puts_small((char *)labels[item1], strlen(labels[item1]), 4, 6);
    }
}

static void games_submenu_nav(void)
{
    games_submenu_sel = (games_submenu_sel + 1) % GAMES_COUNT;
    disp_games_submenu();
}

static void games_submenu_select(void)
{
    mode = GAME;
    stop_all_animation();
    switch (games_submenu_sel) {
        case 0:
            game_start((uint16_t *)fb);
            break;
        case 1:
            flappy_start((uint16_t *)fb);
            break;
        case 2:
            pong_start((uint16_t *)fb);
            break;
    }
}

static void enter_games_submenu(void)
{
    games_submenu_sel = 0;
    stop_all_animation();

    btn_onOnePress(KEY1, games_submenu_nav);
    btn_onOnePress(KEY2, games_submenu_nav);
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, games_submenu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, games_submenu_select);
    btn_onLongPress(KEY2, return_to_menu);
#endif

    disp_games_submenu();
}

void return_to_menu()
{
    stop_all_animation();
    tmos_stop_task(common_taskid, CLOCK_TICK);
    tmos_stop_task(common_taskid, STOPWATCH_TICK);
    sw_state = SW_STOPPED;
    clock_active = 0;

    mode = MENU;
    btn_onOnePress(KEY1, menu_up);
    btn_onOnePress(KEY2, menu_down);
#if HW_KEY_COUNT == 4
    btn_onLongPress(KEY1, NULL);
    btn_onLongPress(KEY2, NULL);
    auxbtn_onOnePress(KEY3, menu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, menu_select);
    btn_onLongPress(KEY2, NULL);
#endif
    disp_menu();
}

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

static void mode_setup_normal()
{
	btn_onOnePress(KEY2, bm_transition);
	btn_onLongPress(KEY1, NULL);
	btn_onLongPress(KEY2, return_to_menu);
	reload_bmlist();
	grey_skip = 0;
	if (!grey_play_start()) // a scene or stored pictures come first; KEY2 steps on
		start_normal_animation();
}

static void disp_ble_off()
{
    memset(fb, 0, sizeof(fb));
    fb_puts_small("BLUETOOTH", 9, 4, 0);
    fb_puts_small("OFF", 3, 4, 6);
}

void handle_after_rx()
{
    if (badge_cfg.reset_rx) {
        SYS_ResetExecute();
    } else {
        tmos_stop_task(common_taskid, CLOCK_TICK);
        tmos_stop_task(common_taskid, STOPWATCH_TICK);
        sw_state = SW_STOPPED;
        clock_active = 0;
        stop_all_animation();
        disp_ble_off();
        tmos_start_task(common_taskid, BLE_OFF_DONE, 1500000 / 625);  
    }
}

int main()
{
	SetSysClock(CLK_SOURCE_PLL_60MHz);
	
	debug_init();
	PRINT("\nDebug console is on UART%d\n", DEBUG);

	cdc_onWrite(legacy_usb_rx);
	hiddev_onWrite(legacy_usb_rx);
	usb_start();

	led_init();
	TMR0_TimerInit(LED_TICK);
	TMR0_ITCfg(ENABLE, TMR0_3_IT_CYC_END);
	PFIC_EnableIRQ(TMR0_IRQn);

	bmlist_init(LED_COLS * 4);

	btn_init();
	btn_onOnePress(KEY1, menu_up);
	btn_onOnePress(KEY2, menu_down);
	btn_onLongPress(KEY1, menu_select);

#if HW_KEY_COUNT == 4
	auxbtn_init();
	auxbtn_onOnePress(KEY3, menu_select);
	auxbtn_onOnePress(KEY4, return_to_menu);
#endif

	power_init();
	disp_charging();
	cfg_init();
	xbm_t spl = {
		.bits = &(badge_cfg.splash_bm_bits),
		.w = badge_cfg.splash_bm_w,
		.h = badge_cfg.splash_bm_h,
		.fh = badge_cfg.splash_bm_fh,
	};
	play_splash(&spl, 0, 0, badge_cfg.splash_speedT);

	load_bmlist();

	ble_setup();

	spawn_tasks();
	btn_init_task();
#if HW_KEY_COUNT == 4
	auxbtn_init_task();
#endif
	game_init();
	flappy_init();
	pong_init();
	stop_all_animation();

	/* start playing right away; a long press on KEY2 opens the menu */
	mode = NORMAL;
	btn_onOnePress(KEY1, NULL);
	btn_onOnePress(KEY2, bm_transition);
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
	static uint8_t grey_timer, gcol, gphase;
	int state;

	if (TMR0_GetITFlag(TMR0_3_IT_CYC_END)) {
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
		if (grey_timer) { // back from grey: the fixed 4 kHz tick again
			grey_timer = 0;
			gcol = gphase = 0;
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
