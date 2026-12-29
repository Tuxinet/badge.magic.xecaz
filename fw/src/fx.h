#ifndef __FX_H__
#define __FX_H__

#include <stdint.h>

#define FX_W (44)
#define FX_H (11)

/* Effects engine: draws a "scene" (pictures + a list of steps, made by
 * tools/fxscene.py) as it goes, one display picture per call. No hardware
 * in here, so the same file runs on a PC (tools/fxsim.c).
 *
 * Scene, little endian:
 *   0 number of pictures, 1 number of steps,
 *   2 time per display picture in units of 0.625 ms (0 = 40 = 25 ms; used by main.c),
 *   3 number of the first step that is only shown when the scene is poked
 *     (KEY2); the steps from there on play once. 0 = there are none, and KEY2
 *     goes on to the next step
 *   4 per picture: width, height, offset of its pixels in the scene (16 bit)
 *     pixels: 4 bits each, row by row, high half of a byte first
 *   then per step 20 bytes:
 *     0  kind: 0 dark, 1 view, 2 burst, 3 moire (two sets of rings laid over
 *        each other; uses 12 = ring width in half LEDs, 13 = brightness
 *        0..15, 14 = laps of the rings' middles, and 19),
 *        4 plasma (12 = size of the waves, 8 = normal; 13 = brightness
 *        0..15; 14 = speed, 8 = normal; and 19),
 *        5 tunnel with chequered walls (12 = half the number of squares
 *        around, 13 = brightness, 14 = speed of the flight, 8 = normal,
 *        16 = turning of the walls, signed, 17 = laps of the far end,
 *        18 = how far out (half LEDs) the walls reach full light,
 *        1 = 2: the light grows with the square of the distance, 3: with
 *        its cube;
 *        and 19),
 *        6 two cubes of wire that meet and bounce back (12 = half an
 *        edge in 1/16 LED, 13 = brightness, 14 = number of meetings,
 *        16 = speed of turning, 8 = normal, 17 = 3: a third cube stands
 *        in the middle and is hit from both sides, 17 = 4: four in a
 *        row that pass the push on, the outer two half out of the
 *        display; and 19),
 *        7 chequered board stretched up and down by a wave running along
 *        it (12 = side of a square in half LEDs, 13 = brightness,
 *        14 = speed, 8 = normal, 16 = strength of the wave, 256 = full;
 *        and 19),
 *        8 the picture (1) swings like a door about the upright line
 *        through its middle, in perspective (12 = furthest angle in
 *        1/1024 turns, 13 = the viewer's distance in LEDs, 14 = number of
 *        swings to and fro, 16 = size, 64 = life size, 17 = 1: the door
 *        lies down, hung on the middle line from left to right; 18 and
 *        19),
 *        9 the picture (1), a line of text, runs through from right to
 *        left riding on a wave (12 = height of the wave in 1/16 LED,
 *        13 = its length in LEDs, 14 = its speed, 8 = normal, 16 = size,
 *        64 = life size, 18 and 19),
 *        10 fire from the lower edge (12 = how high it reaches, LEDs,
 *        13 = brightness, 14 = speed, 8 = normal; and 19),
 *        11 liquid metal: drops that flow into one another (12 = how many,
 *        13 = brightness, 14 = speed, 8 = normal; 19 = the picture the
 *        metal sets into, from the ms in bytes 4-5 to those in 6-7),
 *        12 a walk through a maze with imps and a gun (1 = the first of
 *        its four pictures, see doom() in fx.c; 19 = a picture that
 *        melts away at the start),
 *        13 a solid tube along a curve that turns into another one (12 and
 *        13 = the curves: 0 three donuts, 1 double helix; 4 = ms
 *        at which it begins to change, 6 = ms that takes),
 *        14 a square column that is wrung,
 *        15 dice that roll through (12 = half an edge, 1/16 LED),
 *        16 the picture 19 as solid letters that turn,
 *        17 a cloth in the wind with the picture 19 on it,
 *        18 balls that circle and throw shadows on one another;
 *        19 rain on water, 20 flight through a pipe, 21 Saturn, 22 the
 *        bouncing ball of 1984, 23 Newton's cradle, 24 mountains, 25 stars,
 *        26 fire (19 = letters in it), 27 wax, 28 a burst that becomes a
 *        galaxy and then the picture 19;
 *        in 13-28: 17 = 1 fades in, 2 fades out, 3 both
 *     1  picture
 *     2  duration in ms (16 bit)
 *     4  zoom at the start, 6 at the end: log2(zoom) * 256, signed 16 bit
 *        (zoom 1 = one picture pixel per LED)
 *     8  angle at the start, 10 at the end: 1/1024 turns, signed, clockwise
 *     12 pan width, 13 pan height in quarter pixels, 14 laps: the view
 *        moves over the picture in a lying figure 8, laps times
 *     15 flags: 1 = the picture repeats in every direction (its sides
 *        must be powers of two); 2 = the picture on top (19) is dimmer
 *        where the step left an LED dark, so the pattern shows through it;
 *        8 (view) = the picture is drawn a second time, turned the other
 *        way, and the two are added;
 *        16 (view) = the picture flies through from left to right, from
 *        (12) quarter pixels off the middle to as far on the other side;
 *        with 8 the second one flies from right to left;
 *        32 (view) = the view starts (12), (13) half pixels (signed) off
 *        the picture's middle and comes to the middle as it widens;
 *        4 (moire and plasma only) = the picture on top runs through from
 *        right to left in 1/16 LED steps: it enters after the ms in bytes
 *        4-5 and has left the ms in bytes 6-7 before the step ends
 *        64 (with 4) = it moves in whole LEDs, which keeps letters sharp
 *     16 rock: the angle swings by this much (1/256 turns) twice per lap
 *     17 glitch strength 0..3
 *     18 gain in 1/16 (0 = 16 = none): thin lines lose light when turned or shrunk
 *     19 a second picture (its number + 1) on top, still and in the
 *        middle: its lit pixels replace what the step drew
 */
int fx_init(const uint8_t *scene, uint32_t len); // 0 = scene accepted
/* This display is number "place" (1 = top) of "count" one above the other,
 * "pitch" LED rows apart, and draws its part of the whole; the time given to
 * fx_frame() is then the same on all of them. count 0: a badge on its own. */
void fx_wall(int place, int count, int pitch);
void fx_poke(void); // may be called from an interrupt
int fx_step(void); // number of the step being shown
extern uint8_t fx_fine; // the last picture has levels 0..255, evenly spaced for the eye, not 0..15
void fx_frame(uint32_t now_ms, uint8_t *out);   // FX_W * FX_H levels 0..15, row by row

#endif
