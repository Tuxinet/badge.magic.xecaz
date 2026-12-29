#ifndef __WALL_H__
#define __WALL_H__

#include <stdint.h>

/* Several badges one above the other show one picture: all hold the same
 * scene, each draws its own part of it (fx_wall() in fx.c), and their clocks
 * are kept together by radio. Badge 1, the top one, sets the time; the
 * others follow whoever is above them. No hardware in here; tested on a PC
 * by tools/walltest.c. */

#define WALL_ADV_LEN  (18)
#define WALL_MAX      (6)

typedef struct {
	uint8_t place, count, pitch; // 1 = top; pitch: LED rows from one badge to the next
} wall_t;

typedef struct {
	uint8_t synced;
	int16_t err;          // the last correction, ms
	uint16_t heard;
	uint32_t when;        // of the last correction, own clock
} wall_state_t;

extern wall_t wall;       // count < 2: no wall
extern wall_state_t wall_state;
extern uint16_t wall_scene; // checksum of the scene playing

int wall_ok(const wall_t *w);
void wall_set_scene(const uint8_t *d, uint32_t len);
int wall_adv_build(uint8_t *adv, uint32_t local);
/* 1 if it was a wall's packet; takes its time if it comes from above */
int wall_adv_heard(const uint8_t *adv, int len, uint32_t local);
uint32_t wall_time(uint32_t local);
void wall_reset(void);

#endif
