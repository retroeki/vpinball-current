// license:GPLv3+

#pragma once

#include <cctype>
#include <string>

namespace PortraitDmd {

// Portrait (Android): the ScoreView overlay is the score readout. A flasher of the table that shows the same picture
// (VPW Star Wars' "DMD", Jurassic Park LE's "VpmuVrLcd") would show behind and around it, so it is not rendered.
// A DMD mode flasher always is one. A DISPLAY mode flasher is one only when it shows the main LCD of a SPIKE 2 game:
// other displays may be part of the playfield.
inline bool IsShownByScoreView(const bool isDMDMode, const bool isDisplayMode, const std::string& link)
{
   if (isDMDMode)
      return true;
   if (!isDisplayMode)
      return false;
   std::string lower(link);
   for (char& c : lower)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
   return lower == "ctrl://vpmu/display?id=0" || lower == "ctrl://vpmu/display";
}

}
