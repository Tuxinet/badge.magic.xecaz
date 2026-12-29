#include "CH58x_common.h"
#include "sched.h"
#include "radio.h"
#include "peers.h"
#include "wall.h"
#include "fx.h"
#include "usb/usb.h"

#define MEMHEAP    (6 * 1024)
#define NAME_ADDR  (0x7100) // data flash, a page of its own: 'N', length, name
#define ADV_TICKS  (800)    // 500 ms between two advertisements
#define SCAN_TICKS (1920)   // listen for 1.2 s ...
#define REST_TICKS (4000)   // ... then rest for 2.5 s and a bit

/* After a crash the badge starts with the radio off, so that it stays usable
 * and can be updated; switching it off and on tries again. The mark sits in
 * a register that outlives a reset; where it crashed, in the data flash. */
#define CRASH_KEEP (0xA5)
#define CRASH_ADDR (0x7200)

#define WALL_ADDR  (0x7400) // 'W', place, count, pitch
#define WALL_ADV   (160)    // in a wall: every 100 ms, with the time of day in it
#define WALL_FRESH (64)     // every 40 ms: the time in it is never older
#define WALL_REST  (13000)  // once the clocks agree, listen every 9 s or so

#define EV_NAME (1 << 0)
#define EV_TIME (1 << 2) // new time into the wall's advertisement
#define EV_SCAN (1 << 1)
#define EV_APPLY (1 << 3)

static __attribute__((aligned(4))) uint32_t heap[MEMHEAP / 4];
static tmosTaskID task = INVALID_TASK_ID;
static char own[PEER_NAME_MAX + 1];
static volatile uint8_t advertising, scanning;
static uint8_t last_err, safe;
static volatile uint16_t heard, scans;

void radio_forget_crash(void)
{
	R8_GLOB_RESET_KEEP = 0;
}

__HIGH_CODE
__attribute__((used, noinline, noreturn))
void crash_save(uint32_t *sp, uint32_t ra)
{
	uint32_t *b = heap, v; // the library is done for anyway

	PFIC->IRER[0] = 0xffffffff;
	PFIC->IRER[1] = 0xffffffff;
	R8_GLOB_RESET_KEEP = CRASH_KEEP;
	b[0] = 0x48535243; // "CRSH"
	__asm__ volatile("csrr %0, mcause" : "=r"(v));
	b[1] = v;
	__asm__ volatile("csrr %0, mepc" : "=r"(v));
	b[2] = v;
	__asm__ volatile("csrr %0, mtval" : "=r"(v));
	b[3] = v;
	b[4] = (uint32_t)sp;
	b[5] = ra;
	for (int i = 6; i < 64; i++, sp++)
		b[i] = (uint32_t)sp >= 0x20003800 && (uint32_t)sp < 0x2000b800 ? *sp : 0;
	EEPROM_ERASE(CRASH_ADDR, EEPROM_PAGE_SIZE);
	EEPROM_WRITE(CRASH_ADDR, b, 256);
	SYS_ResetExecute();
	while (1)
		;
}

/* instead of the one in CH58x_sys.c, which only restarts */
__HIGH_CODE
__attribute__((naked))
void HardFault_Handler(void)
{
	__asm__ volatile("mv a0, sp\n mv a1, ra\n j crash_save");
}

static void lsi_calib(void)
{
	Calibration_LSI(Level_128);
}

/* takes the place of sched.c: the library brings its own scheduler */
void sched_init(void)
{
	bleConfig_t cfg;
	uint32_t mac[2]; // read from the flash: that wants an aligned buffer

	memset(&cfg, 0, sizeof(cfg));
	cfg.MEMAddr = (uint32_t)heap;
	cfg.MEMLen = MEMHEAP;
	cfg.BufMaxLen = 27;
	cfg.BufNumber = 5;
	cfg.TxNumEvent = 1;
	cfg.TxPower = LL_TX_POWEER_6_DBM;
	cfg.ConnectNumber = 1 | (1 << 2);
	cfg.SelRTCClock = (1 << 7) | 0x02;
	cfg.rcCB = lsi_calib;
	GetMACAddress(mac);
	memcpy(cfg.MacAddr, mac, 6);
	last_err = BLE_LibInit(&cfg);

	sys_safe_access_enable();
	R8_CK32K_CONFIG &= ~(RB_CLK_OSC32K_XT | RB_CLK_XT32K_PON);
	sys_safe_access_enable();
	R8_CK32K_CONFIG |= RB_CLK_INT32K_PON;
	sys_safe_access_disable();
	lsi_calib();
	RTC_InitTime(2020, 1, 1, 0, 0, 0);
	TMOS_TimerInit(0);
}

static uint32_t now_ms(void)
{
	uint32_t t = TMOS_GetSystemClock();
	return t / 8 * 5 + (t % 8) * 5 / 8; // as in main.c
}

static void name_load(void)
{
	uint32_t b[5]; // the flash functions want an aligned buffer
	uint8_t *p = (uint8_t *)b;

	own[0] = 0;
	EEPROM_READ(NAME_ADDR, b, sizeof(b));
	if (p[0] == 'N' && p[1] <= PEER_NAME_MAX)
		peer_name_clean(own, p + 2, p[1]);
}

static void wall_load(void)
{
	uint32_t b;
	uint8_t *p = (uint8_t *)&b;

	EEPROM_READ(WALL_ADDR, &b, 4);
	wall_t w = { p[1], p[2], p[3] };
	if (p[0] != 'W' || !wall_ok(&w))
		memset(&w, 0, sizeof(w));
	wall = w;
	wall_reset();
}

static int radio_wanted(void)
{
	return own[0] || wall.count > 1;
}

static void on_event(gapRoleEvent_t *e)
{
	char name[PEER_NAME_MAX + 1];

	switch (e->gap.opcode) {
	case GAP_DEVICE_INIT_DONE_EVENT:
		tmos_start_task(task, EV_SCAN, 800);
		break;
	case GAP_DEVICE_INFO_EVENT:
		heard++;
		if (wall.count > 1) { // no greetings in a wall
			wall_adv_heard(e->deviceInfo.pEvtData, e->deviceInfo.dataLen, now_ms());
			break;
		}
		if (peer_adv_parse(e->deviceInfo.pEvtData, e->deviceInfo.dataLen, name))
			peer_heard(now_ms(), e->deviceInfo.addr, e->deviceInfo.rssi, name);
		break;
	case GAP_DEVICE_DISCOVERY_EVENT:
		scanning = 0;
		// not in step with the other badges
		tmos_start_task(task, EV_SCAN, tmos_rand() % 800 + (wall.count < 2 ?
				REST_TICKS : wall_state.synced ? WALL_REST : 160));
		break;
	}
}

static void on_state(gapRole_States_t state, gapRoleEvent_t *e)
{
	advertising = (state & GAPROLE_STATE_ADV_MASK) == GAPROLE_ADVERTISING;
}

static gapRolesCBs_t tx_cb = { on_state, NULL, NULL };
static gapCentralRoleCB_t rx_cb = { NULL, on_event, NULL };
static gapBondCBs_t bond_cb = { NULL, NULL };

static void name_apply(void)
{
	uint8_t adv[PEER_ADV_MAX], on = radio_wanted();
	int iv = wall.count > 1 ? WALL_ADV : ADV_TICKS;

	GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, iv);
	GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, iv);
	if (wall.count > 1) {
		GAPRole_SetParameter(GAPROLE_ADVERT_DATA, wall_adv_build(adv, now_ms()), adv);
		tmos_start_reload_task(task, EV_TIME, WALL_FRESH);
	} else {
		tmos_stop_task(task, EV_TIME);
	}
	if (own[0] && wall.count < 2)
		GAPRole_SetParameter(GAPROLE_ADVERT_DATA, peer_adv_build(adv, own), adv);
	GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, 1, &on);
}

static uint16_t radio_task(tmosTaskID id, uint16_t ev)
{
	if (ev & SYS_EVENT_MSG) {
		uint8_t *m = tmos_msg_receive(id);
		if (m)
			tmos_msg_deallocate(m);
		return ev ^ SYS_EVENT_MSG;
	}
	if (ev & EV_NAME) {
		uint8_t off = 0;
		name_load();
		wall_load();
		fx_wall(wall.place, wall.count, wall.pitch);
		// a new interval counts from the next start of the sending
		GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, 1, &off);
		tmos_start_task(id, EV_APPLY, 480);
		return ev ^ EV_NAME;
	}
	if (ev & EV_APPLY) {
		name_apply();
		tmos_start_task(id, EV_SCAN, 160);
		return ev ^ EV_APPLY;
	}
	if (ev & EV_TIME) {
		uint8_t adv[PEER_ADV_MAX];
		GAPRole_SetParameter(GAPROLE_ADVERT_DATA, wall_adv_build(adv, now_ms()), adv);
		return ev ^ EV_TIME;
	}
	if (ev & EV_SCAN) {
		if (scanning) { // still at it; ask again later, should its end never be told
			scanning = 0;
			tmos_start_task(id, EV_SCAN, 4000);
			return ev ^ EV_SCAN;
		}
		// the top badge of a wall sets the time and has nothing to listen for
		uint8_t r = radio_wanted() && !(wall.count > 1 && wall.place == 1) ?
				GAPRole_CentralStartDiscovery(DEVDISC_MODE_ALL,
				FALSE, FALSE) : 1;
		if (r == SUCCESS) {
			scanning = 1;
			scans++;
			// asks again by itself should the end of a scan never be told
			tmos_start_task(id, EV_SCAN, 16000);
		} else {
			if (r != 1)
				last_err = r;
			tmos_start_task(id, EV_SCAN, REST_TICKS);
		}
		return ev ^ EV_SCAN;
	}
	return 0;
}

void radio_init(void)
{
	uint8_t type = GAP_ADTYPE_ADV_NONCONN_IND, res = 0;

	name_load();
	safe = R8_GLOB_RESET_KEEP == CRASH_KEEP;
	wall_load();
	if (safe)
		return;
	task = TMOS_ProcessEventRegister(radio_task);
	/* Sending and listening at once: of the library's roles only this pair
	 * may be used together. Broadcaster and observer would each start the
	 * whole stack, over the other one (crashed, 2026-12-29). Nobody can
	 * connect: the advertisements say so. */
	GAPRole_PeripheralInit();
	GAPRole_CentralInit();
	GAPRole_SetParameter(GAPROLE_ADV_EVENT_TYPE, 1, &type);
	GAPRole_SetParameter(GAPROLE_MAX_SCAN_RES, 1, &res);
	GAP_SetParamValue(TGAP_DISC_SCAN, SCAN_TICKS);
	GAP_SetParamValue(TGAP_FILTER_ADV_REPORTS, FALSE);
	name_apply();
	uint8_t r = GAPRole_PeripheralStartDevice(task, &bond_cb, &tx_cb);
	if (r)
		last_err = r;
	r = GAPRole_CentralStartDevice(task, &bond_cb, &rx_cb);
	if (r)
		last_err = r;
	tmos_start_task(task, EV_SCAN, 3200); // in case "init done" goes to the other role
}

/* runs in the USB interrupt, like the other commands */
uint8_t radio_usb_cmd(uint8_t *params, uint16_t len)
{
	static uint8_t r[64];
	uint8_t op = params[0] & 0x7f, st = 0;

	memset(r, 0, sizeof(r));
	if (op == 0) {
		uint32_t b[5];
		uint8_t *p = (uint8_t *)b;
		if (len < 2 || params[1] > PEER_NAME_MAX || 2 + params[1] > len) {
			st = 1;
		} else {
			memset(b, 0, sizeof(b));
			p[0] = 'N';
			p[1] = params[1];
			memcpy(p + 2, params + 2, params[1]);
			if (EEPROM_ERASE(NAME_ADDR, EEPROM_PAGE_SIZE))
				st = 2;
			else if (EEPROM_WRITE(NAME_ADDR, b, sizeof(b)))
				st = 3;
			else
				tmos_set_event(task, EV_NAME);
		}
	} else if (op == 1) {
		uint16_t v;
		r[6] = advertising | (scanning << 1) | (safe << 2);
		r[7] = last_err;
		v = heard;
		memcpy(r + 8, &v, 2);
		v = scans;
		memcpy(r + 10, &v, 2);
		memcpy(r + 12, own, PEER_NAME_MAX);
	} else if (op == 2 && len >= 2 && params[1] < PEERS_MAX) {
		const peer_t *p = &peers[params[1]];
		uint32_t age = now_ms() - p->seen;
		r[6] = p->used;
		r[7] = (uint8_t)(p->rssi16 / 16);
		memcpy(r + 8, &age, 4);
		r[12] = p->greeted;
		memcpy(r + 13, p->addr, 6);
		memcpy(r + 20, p->name, PEER_NAME_MAX);
	} else if (op == 4) { // place in a wall: place, count, pitch; all 0: none
		uint32_t b = 0;
		uint8_t *p = (uint8_t *)&b;
		wall_t w = { 0, 0, 0 };
		if (len >= 4)
			w = (wall_t){ params[1], params[2], params[3] };
		if (len < 4 || (w.count && !wall_ok(&w))) {
			st = 1;
		} else {
			p[0] = 'W', p[1] = w.place, p[2] = w.count, p[3] = w.pitch;
			if (EEPROM_ERASE(WALL_ADDR, EEPROM_PAGE_SIZE))
				st = 2;
			else if (EEPROM_WRITE(WALL_ADDR, &b, 4))
				st = 3;
			else
				tmos_set_event(task, EV_NAME);
		}
	} else if (op == 5) {
		uint32_t now = now_ms(), v = wall_time(now);
		r[6] = wall.place, r[7] = wall.count, r[8] = wall.pitch;
		r[9] = wall_state.synced;
		memcpy(r + 10, &wall_state.err, 2);
		memcpy(r + 12, &wall_state.heard, 2);
		memcpy(r + 14, &wall_scene, 2);
		memcpy(r + 16, &v, 4);
		v = now - wall_state.when;
		memcpy(r + 20, &v, 4);
	} else if (op == 3 && len >= 2 && params[1] < 6) {
		uint32_t b[12]; // the last crash, 12 words at a time
		EEPROM_READ(CRASH_ADDR + params[1] * 48, b, params[1] == 5 ? 16 : 48);
		memcpy(r + 8, b, sizeof(b));
	} else {
		st = 1;
	}
	if (params[0] & 0x80) {
		memcpy(r, "xpee", 4);
		r[4] = op;
		r[5] = st;
		hiddev_fill_IN(r, sizeof(r));
	}
	return st;
}
