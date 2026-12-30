// license:GPLv3+

#pragma once

#include <atomic>
#include <thread>

// Playing or paused, as the app asks for it. Pausing and resuming run the table's script (Table1_Paused, Table1_UnPaused),
// and the script engine takes one thread at a time: from the app's own thread they ran beside the timers of the game
// thread, and the app crashed. So what the app asks for waits here until the game thread takes it, before its next frame.
class PlayStateRequest final
{
public:
   // Any thread. On the game thread itself (the iPhone's app runs there) it is done at once.
   template <typename Apply> void Ask(const bool play, Apply&& apply)
   {
      if (m_gameThread.load() == std::this_thread::get_id())
      {
         m_asked.store(NOTHING);
         apply(play);
      }
      else
         m_asked.store(play ? PLAY : PAUSE); // the last one counts
   }

   // The game thread, before each frame
   template <typename Apply> void Take(Apply&& apply)
   {
      m_gameThread.store(std::this_thread::get_id());
      if (const int asked = m_asked.exchange(NOTHING); asked != NOTHING)
         apply(asked == PLAY);
   }

   // The table is closed: what was asked for was meant for it
   void Drop() { m_asked.store(NOTHING); }

private:
   enum { NOTHING, PLAY, PAUSE };
   std::atomic<int> m_asked { NOTHING };
   std::atomic<std::thread::id> m_gameThread {};
};
