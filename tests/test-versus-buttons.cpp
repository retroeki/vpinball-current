// Which buttons a table gets before a match against another player begins (src/core/versus/VersusButtons.h). The other
// player sees the flippers of this table move only when it was photographed with the flippers down and with them up, so
// nobody may play before that is done. A match had flippers that stood still because of a button pressed too early.
//
//    g++ -std=c++20 -Isrc tests/test-versus-buttons.cpp -o /tmp/tvb && /tmp/tvb
#include "core/versus/VersusButtons.h"

#include <cstdio>

static int failures = 0;
static void check(const bool ok, const char *what)
{
   printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
   failures += !ok;
}

int main()
{
   constexpr bool FLIPPER = true, START = false, HOLDS = true, BEGUN = false, TAKEN = true, OPEN = false, TAKING = false, BETWEEN = true;

   // Before GO, while the photos are taken
   check(VersusButtonWaits(FLIPPER, HOLDS, OPEN, 0, TAKING), "before GO, no photo yet: a flipper button waits");
   check(VersusButtonWaits(FLIPPER, HOLDS, OPEN, 1, TAKING), "before GO, during the first photo: a flipper button waits");
   check(VersusButtonWaits(FLIPPER, HOLDS, OPEN, 3, TAKING), "before GO, a dark table is photographed again: a flipper button waits");
   check(VersusButtonWaits(START, HOLDS, OPEN, 1, TAKING), "before GO, during the first photo: Start waits");

   // Before GO, with the photos taken
   check(!VersusButtonWaits(FLIPPER, HOLDS, TAKEN, 1, TAKING), "before GO, photos taken: the flippers can be tried");
   check(VersusButtonWaits(START, HOLDS, TAKEN, 1, TAKING), "before GO, photos taken: Start still waits");

   // A game that nobody holds back, as in HIGH SCORE, or after GO
   check(VersusButtonWaits(FLIPPER, BEGUN, OPEN, 0, TAKING), "not held back, no photo yet: a flipper button waits");
   check(VersusButtonWaits(START, BEGUN, OPEN, 1, TAKING), "not held back, during the first photo: Start waits");
   check(!VersusButtonWaits(FLIPPER, BEGUN, OPEN, 2, TAKING), "after GO, a dark table is photographed again: the player goes first");
   check(!VersusButtonWaits(START, BEGUN, OPEN, 2, TAKING), "after GO, a dark table is photographed again: Start works");
   check(!VersusButtonWaits(FLIPPER, BEGUN, OPEN, 1, BETWEEN), "after GO, the first photo was too dark and the next is still to come: the player goes first");
   check(VersusButtonWaits(FLIPPER, HOLDS, OPEN, 1, BETWEEN), "before GO, the first photo was too dark and the next is still to come: a flipper button waits");
   check(VersusButtonWaits(FLIPPER, BEGUN, OPEN, 0, BETWEEN), "not held back, the first photo is still to come: a flipper button waits");
   check(!VersusButtonWaits(FLIPPER, BEGUN, TAKEN, 1, TAKING), "after GO: the flippers work");
   check(!VersusButtonWaits(START, BEGUN, TAKEN, 1, TAKING), "after GO: Start works");

   // A photo that somebody played in has flippers that did not go up for it
   check(VersusPhotoCounts(false, false), "nobody plays, the first photo: counts");
   check(VersusPhotoCounts(false, true), "nobody plays, a lighter photo: counts");
   check(!VersusPhotoCounts(true, true), "somebody plays, there is a photo already: that one stays");
   check(VersusPhotoCounts(true, false), "somebody plays, there is none yet: better than nothing");

   printf(failures ? "%d FAILED\n" : "all passed\n", failures);
   return failures != 0;
}
