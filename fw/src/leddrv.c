#include "leddrv.h"

#define LED_PINCOUNT (23)

#ifdef GREY_FINE
static uint32_t pin_b[LED_PINCOUNT], all_b;
static uint16_t pin_a[LED_PINCOUNT], all_a;
#endif

static uint32_t g_pindrive_strong;

typedef enum {
	FLOATING,
	LOW,
	HIGH,
} tristate_t;

typedef struct pinbank {
	volatile uint8_t *base;

	uint32_t bankpins_mask;

	uint32_t out_val;
	uint32_t dir_val;
	uint32_t drv_val;
} pinbank_t;

typedef struct pindesc {
	pinbank_t *bank;
	uint32_t pin_mask;
} pindesc_t;

static struct pinbanks {
	pinbank_t A;
	pinbank_t B;
} g_PinBanks;


static void gpio_pin_set(const pindesc_t *desc, tristate_t state)
{
	switch(state) {
	case FLOATING:
		desc->bank->dir_val &= ~desc->pin_mask;
		break;
	case HIGH:
		desc->bank->dir_val |= desc->pin_mask;
		desc->bank->out_val |= desc->pin_mask;
		break;
	default:
		desc->bank->dir_val |= desc->pin_mask;
		desc->bank->out_val &= ~desc->pin_mask;
	}
}

static void gpio_bank_tristate(pinbank_t *bank)
{
	volatile uint32_t *out = (volatile uint32_t *)(bank->base + GPIO_OUT);
	volatile uint32_t *drv = (volatile uint32_t *)(bank->base + GPIO_PD_DRV);
	volatile uint32_t *dir = (volatile uint32_t *)(bank->base + GPIO_DIR);
	uint32_t bankpins_mask;

	// Get state for pins we do NOT control
	bankpins_mask = bank->bankpins_mask;
	bank->out_val =
		(bank->out_val & bankpins_mask) | (*out & ~bankpins_mask);
	bank->dir_val =
		(bank->dir_val & bankpins_mask) | (*dir & ~bankpins_mask);
	bank->drv_val =
		(g_pindrive_strong & bank->dir_val & bankpins_mask) | (*drv & ~bankpins_mask);

	// ... and tristate pins, we DO control
	*dir = (bank->dir_val & ~bankpins_mask);
}

static void gpio_bank_apply(pinbank_t *bank)
{
	volatile uint32_t *out = (volatile uint32_t *)(bank->base + GPIO_OUT);
	volatile uint32_t *drv = (volatile uint32_t *)(bank->base + GPIO_PD_DRV);
	volatile uint32_t *dir = (volatile uint32_t *)(bank->base + GPIO_DIR);

	*out = bank->out_val;
	*drv = bank->drv_val;
	*dir = bank->dir_val;
}

#define GPIO_APPLY_ALL() do { \
	gpio_bank_tristate(&g_PinBanks.A); \
	gpio_bank_tristate(&g_PinBanks.B); \
	gpio_bank_apply(&g_PinBanks.A); \
	gpio_bank_apply(&g_PinBanks.B); \
} while (0)


#define PINDESC(bank_, pinnr_) { \
	&g_PinBanks.bank_ , \
	GPIO_Pin_##pinnr_ \
}

static const pindesc_t led_pins[LED_PINCOUNT] = {
	PINDESC(A, 15), // A
	PINDESC(B, 18), // B
	PINDESC(B, 0),  // C
	PINDESC(B, 7),  // D
	PINDESC(A, 12), // E
	PINDESC(A, 10), // F
	PINDESC(A, 11), // G
	PINDESC(B, 9),  // H
	PINDESC(B, 8),  // I
#ifdef HARDWARE_REV3
	PINDESC(B, 17), // J
#else
	PINDESC(B, 15), // J
#endif
#ifdef HARDWARE_REV3
	PINDESC(B, 16), // K
#else
	PINDESC(B, 14), // K
#endif
	PINDESC(B, 13), // L
	PINDESC(B, 12), // M
	PINDESC(B, 5),  // N
	PINDESC(A, 4),  // O
	PINDESC(B, 3),  // P
	PINDESC(B, 4),  // Q
	PINDESC(B, 2),  // R
	PINDESC(B, 1),  // S
#if defined(HARDWARE_REV3) || defined(LED_PIN_T_B6)
	PINDESC(B, 6), // T
#else
	PINDESC(B, 23), // T
#endif
	PINDESC(B, 21), // U
	PINDESC(B, 20), // V
	PINDESC(B, 19), // W
};

void led_init()
{
	int i;

	g_PinBanks.A.base = BA_PA;
	g_PinBanks.B.base = BA_PB;
	for (i = 0; i < LED_PINCOUNT; i++) {
		led_pins[i].bank->bankpins_mask |= led_pins[i].pin_mask;
#ifdef GREY_FINE
		if (led_pins[i].bank == &g_PinBanks.A)
			pin_a[i] = led_pins[i].pin_mask, all_a |= led_pins[i].pin_mask;
		else
			pin_b[i] = led_pins[i].pin_mask, all_b |= led_pins[i].pin_mask;
#endif
	}
}

void leds_releaseall() {
	for (int i=0; i<LED_PINCOUNT; i++)
		gpio_pin_set(led_pins + i, FLOATING);
	g_pindrive_strong = 0x00000000;
	GPIO_APPLY_ALL();
}

//applies the calculated output and direction states to both banks
static inline void led_apply_bank_states(uint32_t out_A, uint32_t dir_A, uint32_t out_B, uint32_t dir_B)
{
	gpio_bank_tristate(&g_PinBanks.A);
	gpio_bank_tristate(&g_PinBanks.B);

	g_PinBanks.A.out_val = (g_PinBanks.A.out_val & ~g_PinBanks.A.bankpins_mask) | out_A;
	g_PinBanks.A.dir_val = (g_PinBanks.A.dir_val & ~g_PinBanks.A.bankpins_mask) | dir_A;
	g_PinBanks.A.drv_val = (g_PinBanks.A.drv_val & ~g_PinBanks.A.bankpins_mask) | (g_pindrive_strong & dir_A);

	g_PinBanks.B.out_val = (g_PinBanks.B.out_val & ~g_PinBanks.B.bankpins_mask) | out_B;
	g_PinBanks.B.dir_val = (g_PinBanks.B.dir_val & ~g_PinBanks.B.bankpins_mask) | dir_B;
	g_PinBanks.B.drv_val = (g_PinBanks.B.drv_val & ~g_PinBanks.B.bankpins_mask) | (g_pindrive_strong & dir_B);

	gpio_bank_apply(&g_PinBanks.A);
	gpio_bank_apply(&g_PinBanks.B);
}

static void led_write2dcol_raw(int dcol, uint32_t val)
{
	int on_count;
	uint32_t out_A = 0, dir_A = 0;
	uint32_t out_B = 0, dir_B = 0;

	if (led_pins[dcol].bank == &g_PinBanks.A) {
		dir_A |= led_pins[dcol].pin_mask;
		out_A |= led_pins[dcol].pin_mask;
	} else {
		dir_B |= led_pins[dcol].pin_mask;
		out_B |= led_pins[dcol].pin_mask;
	}

	on_count = 0;
	for (int i=0; i<LED_PINCOUNT; i++) {
		if (i == dcol) continue;
		if (val & 0x01) {
			on_count++;
			if (led_pins[i].bank == &g_PinBanks.A) {
				dir_A |= led_pins[i].pin_mask;
			} else {
				dir_B |= led_pins[i].pin_mask;
			}
		}
		val >>= 1;
	}

	g_pindrive_strong = 0x00000000;
	if (on_count > 5)
		g_pindrive_strong = 0xFFFFFFFF;

	led_apply_bank_states(out_A, dir_A, out_B, dir_B);
}

static uint32_t combine_cols(uint16_t col1_val, uint16_t col2_val)
{
	uint32_t dval = 0;
	dval |= ((col1_val & 0x01) << (LED_ROWS*2));
	dval |= ((col2_val & 0x01) << (LED_ROWS*2+1));
	for (int i=0; i<LED_ROWS; i++) {
		col1_val >>= 1;
		col2_val >>= 1;

		dval >>= 2;
		dval |= ((col1_val & 0x01) << (LED_ROWS*2));
		dval |= ((col2_val & 0x01) << (LED_ROWS*2+1));
	}
	return dval;
}

void led_write2dcol(int dcol, uint16_t col1_val, uint16_t col2_val)
{
	// first leds in first two columns are switched
	if (dcol == 0) {
		uint16_t b1 = col1_val & 0x01;
		uint16_t b2 = col2_val & 0x01;
		col1_val = (col1_val & 0xFFFE) | b2;
		col2_val = (col2_val & 0xFFFE) | b1;
	}
	led_write2dcol_raw(dcol, combine_cols(col1_val, col2_val));
}

void led_write2row_raw(int row, int which_half, uint32_t val)
{
	int on_count;
	uint32_t out_A = 0, dir_A = 0;
	uint32_t out_B = 0, dir_B = 0;

	row = row*2 + (which_half != 0);

	if (led_pins[row].bank == &g_PinBanks.A) {
		dir_A |= led_pins[row].pin_mask;
	} else {
		dir_B |= led_pins[row].pin_mask;
	}

	on_count = 0;
	for (int i=0; i<LED_PINCOUNT; i++) {
		if (i == row) continue;
		if (val & 0x01) {
			on_count++;
			if (led_pins[i].bank == &g_PinBanks.A) {
				dir_A |= led_pins[i].pin_mask;
				out_A |= led_pins[i].pin_mask;
			} else {
				dir_B |= led_pins[i].pin_mask;
				out_B |= led_pins[i].pin_mask;
			}
		}
		val >>= 1;
	}

	g_pindrive_strong = 0x00000000;
	if (on_count > 5)
		g_pindrive_strong = 0xFFFFFFFF;

	led_apply_bank_states(out_A, dir_A, out_B, dir_B);
}

#ifdef GREY_FINE
__HIGH_CODE
__attribute__((noinline, optimize("O2")))
void led_fine_pack(const uint8_t *lv, const uint8_t *lut, fine_t *f)
{
	for (int d = 0; d < LED_COLS / 2; d++) {
		uint32_t a[FINE_PLANES] = { 0 }, b[FINE_PLANES] = { 0 };
		uint8_t n[FINE_PLANES] = { 0 };
		const uint8_t *q = lv + 2 * d;
		for (int i = 0; i < 2 * LED_ROWS; i++) {
			// the first LEDs of the first two columns are swapped, as in led_write2dcol()
			int v = lut[q[(d || i > 1) ? (i & 1) : !i]];
			if (i & 1)
				q += LED_COLS;
			if (!v)
				continue;
			int pin = i + (i >= d); // the pin that feeds the pair is left out
			uint32_t pa = pin_a[pin], pb = pin_b[pin];
			for (int p = 0; v; p++, v >>= 1)
				if (v & 1)
					a[p] |= pa, b[p] |= pb, n[p]++;
		}
		for (int p = 0; p < FINE_PLANES; p++) {
			if (n[p])
				a[p] |= pin_a[d], b[p] |= pin_b[d];
			f->a[d][p] = a[p];
			f->b[d][p] = b[p] | (n[p] > 5 ? 1u << 31 : 0); // as in led_write2dcol_raw()
		}
	}
}

#define T0_START(end) do { \
		R32_TMR0_CNT_END = (end); \
		R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR; \
		R8_TMR0_CTRL_MOD = RB_TMR_COUNT_EN; \
	} while (0)

/* The first four slices, 35 us together, are waited out right here: they are
 * too short for an interrupt each. */
__HIGH_CODE
__attribute__((noinline, optimize("O2")))
int led_fine_step(const fine_t *f, int restart)
{
	static uint8_t col, phase;
	static uint32_t dira, dirb, drva, drvb; // what the ports' other pins want

	if (restart)
		col = phase = 0;
	const uint32_t *b = f->b[col];
	const uint16_t *a = f->a[col];
#define SLICE(p) do { \
		uint32_t vb = b[p], s = (uint32_t)((int32_t)vb >> 31); \
		uint32_t xa = dira | a[p], xb = dirb | (vb & 0x7fffffff); \
		R32_PA_PD_DRV = drva | (s & all_a); \
		R32_PB_PD_DRV = drvb | (s & all_b); \
		R32_PA_DIR = xa; \
		R32_PB_DIR = xb; \
	} while (0)
	if (phase == 0) {
		// all LEDs off, then the next pair's feeding pin up
		dira = R32_PA_DIR & ~(uint32_t)all_a;
		dirb = R32_PB_DIR & ~all_b;
		R32_PA_DIR = dira;
		R32_PB_DIR = dirb;
		drva = R32_PA_PD_DRV & ~(uint32_t)all_a;
		drvb = R32_PB_PD_DRV & ~all_b;
		R32_PA_OUT = (R32_PA_OUT & ~(uint32_t)all_a) | pin_a[col];
		R32_PB_OUT = (R32_PB_OUT & ~all_b) | pin_b[col];
		T0_START(0x3ffffff);
		SLICE(0);
		while (R32_TMR0_COUNT < FINE_UNIT)
			;
		SLICE(1);
		while (R32_TMR0_COUNT < FINE_UNIT * 3)
			;
		SLICE(2);
		while (R32_TMR0_COUNT < FINE_UNIT * 7)
			;
		T0_START(FINE_UNIT * 8);
		SLICE(3);
		phase = 4;
		return 0;
	}
	T0_START(FINE_UNIT << phase);
	SLICE(phase);
	if (++phase < FINE_PLANES)
		return 0;
	phase = 0;
	if (++col < LED_COLS / 2)
		return 0;
	col = 0;
	return 1;
}
#endif
