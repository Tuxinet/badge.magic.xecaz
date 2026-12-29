#ifndef __PEERS_H__
#define __PEERS_H__

#include <stdint.h>

/* Badges that greet each other: who is near, and the greeting on the
 * display. No hardware in here, so the same file is tested on a PC
 * (tools/peerstest.c). Times are in ms and may wrap. */

#define PEER_NAME_MAX  (16)
#define PEERS_MAX      (8)
#define PEER_ADV_MAX   (31)

/* Two badges side by side hear each other at only -75 to -80 dBm (measured
 * 2026-12-29), a metre apart hardly at all: whoever is heard is near. */
#define PEER_NEAR_DBM  (-95)    // this strong on average: near
#define PEER_FAR_DBM   (-100)   // this weak: gone, greet again next time
#define PEER_GONE_MS   (120000) // not heard for so long: gone
#define GREET_GAP_MS   (15000) // from the end of one greeting to the next
#define GREET_LED_MS   (80)    // the text moves one whole LED per step

typedef struct {
	uint8_t used, hits, greeted;
	uint8_t addr[6];
	int16_t rssi16;            // average, in 1/16 dBm
	uint32_t seen;
	char name[PEER_NAME_MAX + 1];
} peer_t;

extern peer_t peers[PEERS_MAX];

/* the name as it may be shown: printable ASCII only, cut to size; its length */
int peer_name_clean(char *dst, const uint8_t *src, int len);
/* the advertisement for a name; its length */
int peer_adv_build(uint8_t *adv, const char *name);
/* a received advertisement: 1 and the name if a badge sent it */
int peer_adv_parse(const uint8_t *adv, int len, char *name);
void peer_heard(uint32_t now, const uint8_t *addr, int rssi, const char *name);
/* draws the greeting (44 x 11 levels, row by row); 0 if there is none now */
int peers_draw(uint32_t now, uint8_t *lv);

#endif
