// license:GPLv3+

#pragma once

// The ScoreView box of a table that has both a score display (FlexDMD, ROM DMD, segments) and
// a PuP pack. A phone has one box, and the score display used to take all of it, so the pack's
// videos played unseen. The box now holds both: the video on top, the score underneath across
// the full width. The app still sizes and places a single box; it only gets another shape.
//
// The shape is held for the whole table run: the first video seen sets it, and later clips of
// another shape or a score layout that drops out for a moment do not make the box jump.
//
// Header-only and free of player dependencies so tests/scoreview can check it.

#include <cmath>

namespace ScorePanel {

struct Size
{
   int w = 0, h = 0;
   bool IsValid() const { return w > 0 && h > 0; }
};

class Panel final
{
public:
   // A PuP pack was loaded for the table, or unloaded (forgets its video)
   void SetPackActive(bool active)
   {
      m_packActive = active;
      if (!active)
         m_video = {};
   }

   // The layout the ScoreView plugin draws, reported every frame; 0x0 when it has none
   void SetScore(int w, int h)
   {
      m_hasScore = w > 0 && h > 0;
      if (m_hasScore)
         m_score = { w, h };
   }

   // The video of the pack's main screen; only the first size counts
   void SetVideo(int w, int h)
   {
      if (!m_video.IsValid() && w > 0 && h > 0)
         m_video = { w, h };
   }

   // The score display is being drawn right now
   bool HasScore() const { return m_hasScore; }

   bool IsCombined() const { return m_packActive && m_score.IsValid() && m_video.IsValid(); }

   // Shape of the combined box, in video pixels
   Size GetSize() const { return IsCombined() ? Size { m_video.w, m_video.h + static_cast<int>(std::lround(ScoreHeight())) } : Size {}; }

   // Layout size of the score display
   Size GetScore() const { return m_score; }

   // Share of the box height the video takes, from the top; 0 when not combined
   float GetVideoShare() const { return IsCombined() ? static_cast<float>(m_video.h) / (static_cast<float>(m_video.h) + ScoreHeight()) : 0.f; }

private:
   // Height of the score display once it is as wide as the video
   float ScoreHeight() const { return static_cast<float>(m_video.w) * static_cast<float>(m_score.h) / static_cast<float>(m_score.w); }

   bool m_packActive = false;
   bool m_hasScore = false;
   Size m_score;
   Size m_video;
};

}
