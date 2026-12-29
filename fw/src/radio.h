#ifndef __RADIO_H__
#define __RADIO_H__

#include <stdint.h>

/* Badge to badge over Bluetooth advertisements (build with BADGE_RADIO=1).
 * Without a stored name the radio stays off. */
void radio_init(void); // after sched_init()
void radio_forget_crash(void); // the next start may use the radio again
/* USB magic "xpee", first byte the op, bit 7: answer with a report
 *   0, n, n bytes  store this name (n = 0: none, radio off)
 *   1              state and own name
 *   2, i           entry i of the table of badges heard
 *   3, i           12 words of the record of the last crash (i = 0 .. 5)
 *   4, place, count, pitch   this badge's place in a wall (0, 0, 0: none)
 *   5              the wall: place, clock */
uint8_t radio_usb_cmd(uint8_t *params, uint16_t len);

#endif
