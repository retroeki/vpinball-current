// license:GPLv3+

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// What the engine itself sees of a game, written as the same line log as
// tools/playcheck/recorder.vbs in the app repo, so the server reads both alike.
// Pure logic: no engine types, so it can be tested on the host.
//
//   V 2                     log version
//   M ms text               mark
//   L line leftX rightX     the flipper line
//   P a b c                 memory bytes each S row carries (decimal addresses)
//   S ms realMs balls ticks live moved old touches shots autoFlip steer tail
//   K ms code name 0|1      key
//   U|D|B ms ball x         ball went up / drained / fell back
//   A ms count              balls above the flipper line
//   G ms gravity slopeMin slopeMax lengthL lengthR strengthL strengthR radius mass difficulty
//   W ms switch x y ...     switch closed, with every ball's place
//   N ms tag HEX            ROM memory (load, start, end)

struct PcBall
{
   unsigned id;
   float x, y, vx, vy, vz, radius, mass;
};

struct PcFlipper
{
   bool present = false;
   float x = 0.f, y = 0.f, length = 0.f, angleDeg = 0.f, startAngleDeg = 0.f, strength = 0.f;
};

struct PcTick
{
   uint32_t ms = 0;        // game time
   uint64_t realUs = 0;    // wall clock
   const PcBall* balls = nullptr;
   int nBalls = 0;
   PcFlipper left, right;
   float bottom = 2000.f;  // table bottom, for tables without flippers
   float gravity = 0.f, slopeMin = 0.f, slopeMax = 0.f, difficulty = 0.f;
};

class PlayCheckRecorder final
{
public:
   static constexpr size_t kMaxBytes = 16u << 20;
   static constexpr int kSlots = 400;

   // the score part of an S row, asked for once a second only
   typedef void (*TailFn)(void* ctx, std::string& out);

   PlayCheckRecorder();

   void SetWhere(const std::string& where) { m_where = where; }
   void SetScoreAddresses(const std::vector<int>& addresses);
   // every 10 ms of game time
   void Tick(const PcTick& t, TailFn tail, void* ctx);
   void Key(uint32_t ms, int code, const char* name, bool down);
   void SwitchClosed(uint32_t ms, int sw, const PcBall* balls, int n);
   void Memory(uint32_t ms, const char* tag, const uint8_t* bytes, size_t n);
   void Mark(uint32_t ms, const std::string& text);

   bool Started() const { return m_ready; }
   std::string Copy() const;
   // the newest S row's time and score part, for the messages sent to the server during a tournament game
   bool LastRow(uint32_t& ms, std::string& tail) const;
   size_t Size() const;

private:
   void Say(const std::string& line);
   void Start(const PcTick& t);

   mutable std::mutex m_mutex;
   std::string m_log;
   bool m_capped = false;
   uint32_t m_lastMs = 0;
   bool m_haveRow = false;
   uint32_t m_rowMs = 0;
   std::string m_rowTail;

   std::string m_where = "engine";
   std::vector<int> m_addresses;
   bool m_addressesSaid = false;

   bool m_ready = false;
   uint64_t m_real0 = 0;
   float m_line = 0.f;
   uint32_t m_sec = 0;
   int m_ticks = 0, m_liveT = 0, m_moveT = 0, m_oldT = 0, m_cont = 0, m_shots = 0, m_auto = 0, m_steer = 0;
   int64_t m_flipAt = -9999, m_heldL = -9999, m_heldR = -9999;
   bool m_upL = false, m_upR = false;
   float m_strL = 0.f, m_strR = 0.f;
   int m_above = -1;
   std::string m_phys;
   float m_vx[kSlots] {}, m_vy[kSlots] {};
   int m_same[kSlots] {}, m_side[kSlots] {}, m_touch[kSlots] {}, m_out[kSlots] {};
   float m_upX[kSlots] {};
   std::string m_tail;
};
