// license:GPLv3+

#pragma once

#include "PlayCheckRecorder.h"

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

class Flipper;

// Feeds PlayCheckRecorder from the running Player: balls, flippers, keys, switch closings, the ROM's memory and the
// score. Always on. One recorder step per 10 ms of game time; no disk, no network. The app reads the log when a score
// is sent (VPinballGetPlayCheckLog).
class PlayCheckProbe final
{
public:
   // Set by the app before the table starts: the ROM memory bytes that hold the scores and game state (from its map
   // files), and the script variable that holds the scores of a table without a ROM.
   static void Configure(const std::vector<int>& addresses, const std::string& scoreName);

   PlayCheckProbe() = default;
   ~PlayCheckProbe();

   void OnPhysicsCycle();            // physics thread, every 1 ms cycle
   void OnKey(int code, bool down);  // every key the script receives
   void OnKeyEvent(const DISPPARAMS* params, bool down); // the same, as the script receives it
   std::string Log();                // adds the ROM's memory at this moment ("end")
   bool Beat(uint32_t& ms, std::string& tail) const;

private:
   void Begin();
   void FillTick(PcTick& t);
   void TakeBalls();
   int FetchNvram(int& isRomTable);
   void Snapshot(const char* tag);
   void Tail(std::string& out);
   void ReadScores(std::string& out);
   void ReadScriptScores(std::string& out);
   const char* NameOf(int code) const;
   void DrainSwitches();
   static void TailThunk(void* ctx, std::string& out) { static_cast<PlayCheckProbe*>(ctx)->Tail(out); }
   static void OnSwitchMsg(const unsigned int msgId, void* context, void* msgData);

   PlayCheckRecorder m_rec;
   bool m_begun = false;
   uint32_t m_nextMs = 0;
   std::vector<PcBall> m_balls;
   Flipper* m_left = nullptr;
   Flipper* m_right = nullptr;

   std::mutex m_nvMutex;             // the memory buffer is used from the game thread and the app's thread
   std::vector<uint8_t> m_nv;
   bool m_loadTaken = false;
   std::vector<int> m_addresses;
   std::string m_scoreName;
   bool m_scriptOnly = false;
   int m_scoreState = 0;             // 0 not looked yet, 1 found, -1 not there
   long m_scoreDispId = 0;
   int m_scoreTries = 0;

   std::atomic<unsigned int> m_nvramMsgId { 0 }; // taken on the game thread, read by the app's thread
   unsigned int m_switchMsgId = 0;
   std::mutex m_switchMutex;
   std::vector<int> m_switches;      // closings waiting for the next physics cycle, where the balls can be read
   std::vector<int> m_drain;
   std::vector<uint8_t> m_switchState;
   std::atomic<bool> m_switchPending { false };
};
