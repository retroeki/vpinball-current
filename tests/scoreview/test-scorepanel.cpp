// license:GPLv3+
// The ScoreView box of a table with both a score display and a PuP pack: the video on top, the
// score underneath, one box for the app to size and place.
//   g++ -std=c++20 -Ilib/src -Iplugins/scoreview tests/scoreview/test-scorepanel.cpp -o /tmp/tsp && /tmp/tsp
#include "ScorePanel.h"
#include "ScoreViewLayoutChoice.h"

#include <cmath>
#include <cstdio>

static int g_fail = 0;
#define CHECK(cond, msg) do { if (cond) printf("PASS  %s\n", msg); else { printf("FAIL  %s\n", msg); ++g_fail; } } while (0)

static bool Near(float a, float b, float tolerance = 0.01f) { return std::fabs(a - b) <= tolerance; }
static float Aspect(const ScorePanel::Size& s) { return static_cast<float>(s.w) / static_cast<float>(s.h); }

// Michael Jackson 3.3: a 128x32 FlexDMD score and 1366x768 videos.
static ScorePanel::Panel Michael()
{
   ScorePanel::Panel p;
   p.SetPackActive(true);
   p.SetScore(128, 32);
   p.SetVideo(1366, 768);
   return p;
}

static void TestPanel()
{
   {
      ScorePanel::Panel p;
      p.SetScore(128, 32);
      CHECK(!p.IsCombined() && p.HasScore() && p.GetVideoShare() == 0.f, "score only: not combined");
      p.SetVideo(1366, 768);
      CHECK(!p.IsCombined(), "a video without an active pack: not combined");
   }
   {
      ScorePanel::Panel p;
      p.SetPackActive(true);
      p.SetVideo(1366, 768);
      CHECK(!p.IsCombined() && !p.HasScore(), "PuP pack only: not combined");
      p.SetScore(0, 0);
      CHECK(!p.IsCombined(), "PuP pack with no score layout: not combined");
   }
   {
      ScorePanel::Panel p;
      p.SetPackActive(true);
      p.SetScore(128, 32);
      CHECK(!p.IsCombined(), "pack loaded but no video has played yet: the score keeps the box");
   }
   {
      const ScorePanel::Panel p = Michael();
      CHECK(p.IsCombined(), "score and video: combined");
      // At any width W the video takes W * 768/1366 and the score W / 4
      CHECK(Near(Aspect(p.GetSize()), 1.f / (768.f / 1366.f + 0.25f), 0.003f), "combined shape: video height plus score height");
      CHECK(Near(p.GetVideoShare(), (768.f / 1366.f) / (768.f / 1366.f + 0.25f), 0.001f), "video share of the height");
      CHECK(p.GetScore().w == 128 && p.GetScore().h == 32, "the score layout size is still available");
   }
   {
      ScorePanel::Panel p = Michael();
      const ScorePanel::Size before = p.GetSize();
      p.SetVideo(640, 480);
      p.SetVideo(0, 0);
      CHECK(p.GetSize().w == before.w && p.GetSize().h == before.h, "later clips of another shape, or none: the box does not move");
      p.SetScore(0, 0);
      CHECK(p.IsCombined() && !p.HasScore() && p.GetSize().h == before.h, "score layout gone for a moment: the box does not move");
   }
   {
      ScorePanel::Panel p = Michael();
      p.SetPackActive(false);
      CHECK(!p.IsCombined(), "pack unloaded: back to the score alone");
      p.SetPackActive(true);
      CHECK(!p.IsCombined(), "next pack: waits for its own first video");
      p.SetVideo(640, 480);
      CHECK(Near(p.GetVideoShare(), 0.75f, 0.002f), "next pack: its own shape");
   }
}

static void TestPlace()
{
   using ScoreView::LayoutChoice::Place;
   using ScoreView::LayoutChoice::Placement;
   {
      const Placement p = Place(512.f, 256.f, 128.f, 32.f, 1.f);
      CHECK(Near(p.srcW, 128.f) && Near(p.srcH, 64.f) && Near(p.x, 0.f) && Near(p.y, 16.f), "whole box, box taller than the layout: centred");
   }
   {
      const Placement p = Place(512.f, 64.f, 128.f, 32.f, 1.f);
      CHECK(Near(p.srcW, 256.f) && Near(p.srcH, 32.f) && Near(p.x, 64.f) && Near(p.y, 0.f), "whole box, box wider than the layout: centred");
   }
   {
      // The box the app gives Michael at Large: 512x416, the score in the bottom 128 pixels
      const Placement p = Place(512.f, 416.f, 128.f, 32.f, 128.f / 416.f);
      CHECK(Near(p.srcW, 128.f) && Near(p.srcH, 104.f) && Near(p.x, 0.f) && Near(p.y, 0.f), "score strip: full width at the bottom");
   }
   {
      // A box not shaped for the pair yet (64x64 probe): the strip stays inside its share
      const Placement p = Place(64.f, 64.f, 128.f, 32.f, 0.5f);
      const float bottom = p.y / p.srcH * 64.f, top = (p.y + 32.f) / p.srcH * 64.f;
      CHECK(bottom >= -0.01f && top <= 32.01f, "score strip stays inside its share of any box");
   }
}

int main()
{
   TestPanel();
   TestPlace();
   printf("%s (%d failures)\n", g_fail ? "FAILURES" : "ALL PASS", g_fail);
   return g_fail ? 1 : 0;
}
