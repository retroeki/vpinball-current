// license:GPLv3+
//
// Which of a table's own display flashers are hidden in portrait, where the ScoreView shows the same picture.
//   g++ -std=c++17 -Isrc tests/test-portrait-dmd.cpp -o /tmp/pd && /tmp/pd

#include "parts/PortraitDmd.h"

#include <cstdio>

static int failures = 0;
static void Check(const bool got, const bool want, const char* const what)
{
   printf("%s  %s\n", got == want ? "PASS" : "FAIL", what);
   if (got != want)
      failures++;
}

int main()
{
   using PortraitDmd::IsShownByScoreView;
   // DMD mode: hidden whatever its source, as before
   Check(IsShownByScoreView(true, false, ""), true, "DMD flasher without a link");
   Check(IsShownByScoreView(true, false, "ctrl://flexdmd/display?id=1"), true, "DMD flasher with a link");
   // The SPIKE 2 game's own LCD
   Check(IsShownByScoreView(false, true, "ctrl://VPMU/display?id=0"), true, "SPIKE 2 LCD (Jurassic Park LE VpmuVrLcd)");
   Check(IsShownByScoreView(false, true, "ctrl://vpmu/display?ID=0"), true, "SPIKE 2 LCD, other case");
   Check(IsShownByScoreView(false, true, "ctrl://VPMU/display"), true, "SPIKE 2 LCD, no id");
   // Anything else stays
   Check(IsShownByScoreView(false, true, "ctrl://VPMU/display?id=1"), false, "a second display of the game");
   Check(IsShownByScoreView(false, true, "ctrl://VPMU/display?id=01"), false, "an id that only starts with 0");
   Check(IsShownByScoreView(false, true, "ctrl://pinmame/display?id=0"), false, "another controller's display");
   Check(IsShownByScoreView(false, true, ""), false, "display flasher without a link");
   Check(IsShownByScoreView(false, false, "ctrl://VPMU/display?id=0"), false, "plain or segment flasher");
   printf("%s (%d failures)\n", failures ? "FAILURES" : "ALL PASS", failures);
   return failures ? 1 : 0;
}
