// license:GPLv3+

#pragma once

// Picks the PuP screen the Android ScoreView shows above a separate score display (FlexDMD,
// ROM DMD or segments; see lib/src/ScorePanel.h). The score is already on show there, so this
// looks for the pack's videos, unlike PUPManager::DetermineScoreViewScreen and ScoreTracker,
// which look for the PuP screen holding the score. Michael Jackson plays its songs on the
// backglass and only short clips on screen 1.
//
// Header-only and free of plugin dependencies so tests/pup can check it.

#include <vector>

namespace PUP::PanelScreen {

// A top-level screen; triggers and children include those of the screens inside it
struct Candidate
{
   int screenNum;
   bool shown; // neither Off nor MusicOnly
   int triggers; // active triggers that play something
   int children;
};

// The screen with the most triggers, then the most child screens, then the backglass. -1 = none.
inline int Pick(const std::vector<Candidate>& candidates)
{
   constexpr int kBackglass = 2;
   const Candidate* best = nullptr;
   for (const Candidate& c : candidates)
   {
      if (!c.shown)
         continue;
      if (best == nullptr || c.triggers > best->triggers || (c.triggers == best->triggers && c.children > best->children)
         || (c.triggers == best->triggers && c.children == best->children && c.screenNum == kBackglass))
         best = &c;
   }
   return best ? best->screenNum : -1;
}

struct Shape
{
   int w = 0, h = 0;
};

// Shape of a screen that plays nothing itself, from a w x h video on a screen inside it that
// covers rectW x rectH percent of it. Authors fit such a child to its video, so undoing the
// scale gives the screen; when that gives no believable screen shape, 16:9.
inline Shape ScreenShape(int w, int h, float rectW, float rectH)
{
   if (w <= 0 || h <= 0 || rectW <= 0.f || rectH <= 0.f)
      return {};
   const Shape s { static_cast<int>(static_cast<float>(w) * 100.f / rectW + 0.5f), static_cast<int>(static_cast<float>(h) * 100.f / rectH + 0.5f) };
   const float aspect = static_cast<float>(s.w) / static_cast<float>(s.h);
   return (aspect >= 1.f && aspect <= 2.5f) ? s : Shape { 1280, 720 };
}

struct Activity
{
   bool pop = false; // ForcePop or ForcePopBack: on Windows its window only opens for a clip
   bool playing = false;
   bool background = false; // the clip is the screen's background loop
   bool looping = false;
};

// Whether another top-level screen is drawn over the picked one: while a pop screen plays a
// clip that ends by itself.
inline bool ShowsOver(const Activity& a) { return a.pop && a.playing && !a.background && !a.looping; }

}
