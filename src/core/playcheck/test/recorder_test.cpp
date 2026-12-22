// license:GPLv3+
// Host test for PlayCheckRecorder: wsl bash src/core/playcheck/test/build.sh

#include "../PlayCheckRecorder.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

static int g_failed = 0;
#define CHECK(c)                                                                                                                                     \
   do                                                                                                                                                \
   {                                                                                                                                                 \
      if (!(c))                                                                                                                                      \
      {                                                                                                                                              \
         printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                                                                          \
         g_failed++;                                                                                                                                 \
      }                                                                                                                                              \
   } while (0)

static std::vector<std::string> Lines(const std::string& log, char kind)
{
   std::vector<std::string> out;
   std::istringstream in(log);
   std::string l;
   while (std::getline(in, l))
      if (!l.empty() && l[0] == kind && (l.size() == 1 || l[1] == ' '))
         out.push_back(l);
   return out;
}

static PcTick Base(uint32_t ms)
{
   PcTick t;
   t.ms = ms;
   t.realUs = (uint64_t)ms * 1000 + 5000000;
   t.left = { true, 300.f, 1800.f, 120.f, 120.f, 120.f, 2000.f };
   t.right = { true, 600.f, 1800.f, 120.f, -120.f, -120.f, 2000.f };
   t.gravity = 1.6f;
   t.slopeMin = 6.f;
   t.slopeMax = 7.f;
   t.difficulty = 0.2f;
   return t;
}

static int g_tailCalls = 0;
static void Tail(void*, std::string& out)
{
   g_tailCalls++;
   out = "00120000";
}

static void TestUpDrainFellBack()
{
   PlayCheckRecorder r;
   PcBall b { 1, 450.f, 1900.f, 0.f, 0.f, 0.f, 25.f, 1.f };
   uint32_t ms = 10;
   auto step = [&](float x, float y) {
      b.x = x;
      b.y = y;
      PcTick t = Base(ms);
      t.balls = &b;
      t.nBalls = 1;
      r.Tick(t, nullptr, nullptr);
      ms += 10;
   };
   step(450, 1900); // below the line
   step(450, 1600); // up
   step(600, 1950); // down far from where it rose: drained
   step(600, 1600); // up again
   step(605, 1950); // down where it rose: fell back
   const std::string log = r.Copy();
   CHECK(Lines(log, 'U').size() == 2);
   CHECK(Lines(log, 'D').size() == 1);
   CHECK(Lines(log, 'B').size() == 1);
   CHECK(Lines(log, 'D')[0] == "D 30 1 600");
   CHECK(Lines(log, 'L').size() == 1 && Lines(log, 'L')[0] == "L 1800 300 600");
}

static void TestSteerAndAutoFlip()
{
   PlayCheckRecorder r;
   PcBall b { 7, 450.f, 1000.f, 1.f, 0.f, 0.f, 25.f, 1.f };
   for (int k = 1; k <= 100; k++)
   {
      PcTick t = Base(k * 10);
      t.balls = &b;
      t.nBalls = 1;
      // the left flipper rises on its own at 300 ms and comes back at 400 ms
      if (k >= 30 && k < 40)
         t.left.angleDeg = 140.f;
      // the right flipper rises at 600 ms with its key held
      if (k == 59)
         r.Key(t.ms, 0x10003, "right", true);
      if (k >= 60 && k < 70)
         t.right.angleDeg = -140.f;
      r.Tick(t, Tail, nullptr);
   }
   const auto s = Lines(r.Copy(), 'S');
   CHECK(s.size() == 1);
   // ms realMs balls ticks live moved old touches shots autoFlip steer tail
   CHECK(s[0] == "S 1000 990 1 100 100 100 100 0 0 1 95 00120000");
   CHECK(g_tailCalls == 1);
}

static void TestPhysicsOnlyOnChange()
{
   PlayCheckRecorder r;
   PcBall b { 2, 450.f, 1000.f, 0.f, 0.f, 0.f, 25.f, 1.f };
   for (int k = 1; k <= 300; k++)
   {
      PcTick t = Base(k * 10);
      t.balls = &b;
      t.nBalls = 1;
      if (k > 250)
         t.gravity = 1.9f;
      r.Tick(t, nullptr, nullptr);
   }
   const auto g = Lines(r.Copy(), 'G');
   CHECK(g.size() == 2);
   CHECK(g[0] == "G 1000 1.6 6 7 120 120 2000 2000 25 1 0.2");
}

static void TestPauseShowsInRealTime()
{
   PlayCheckRecorder r;
   for (int k = 1; k <= 200; k++)
   {
      PcTick t = Base(k * 10);
      if (k > 100)
         t.realUs += 60000000; // a minute in the menu
      r.Tick(t, nullptr, nullptr);
   }
   const auto s = Lines(r.Copy(), 'S');
   CHECK(s.size() == 2);
   CHECK(s[1].rfind("S 2000 61990 ", 0) == 0);
}

static void TestKeysSwitchesMemory()
{
   PlayCheckRecorder r;
   PcBall bs[2] = { { 1, 100.5f, 200.9f, 0, 0, 0, 25, 1 }, { 2, 300.f, 400.f, 0, 0, 0, 25, 1 } };
   r.SwitchClosed(5, 12, bs, 2); // not started yet: nothing
   PcTick t = Base(10);
   r.Tick(t, nullptr, nullptr);
   r.SwitchClosed(15, 12, bs, 2);
   r.SwitchClosed(16, 13, bs, 0); // no ball: nothing
   r.Key(20, 0x10005, "start", true);
   const uint8_t nv[3] = { 0x00, 0xAB, 0x0F };
   r.Memory(21, "start", nv, 3);
   r.Mark(22, "hello");
   const std::string log = r.Copy();
   CHECK(Lines(log, 'W').size() == 1 && Lines(log, 'W')[0] == "W 15 12 100 200 300 400");
   CHECK(Lines(log, 'K')[0] == "K 20 65541 start 1");
   CHECK(Lines(log, 'N')[0] == "N 21 start 00AB0F");
   CHECK(Lines(log, 'M').back() == "M 22 hello");
   CHECK(Lines(log, 'V')[0] == "V 2");
}

static void TestAddressesOnce()
{
   PlayCheckRecorder r;
   r.SetScoreAddresses({ 10, 11, 300 });
   r.SetScoreAddresses({ 10, 11, 300 });
   CHECK(Lines(r.Copy(), 'P').size() == 1 && Lines(r.Copy(), 'P')[0] == "P 10 11 300");
}

static void TestCap()
{
   PlayCheckRecorder r;
   std::vector<uint8_t> big(1 << 20, 0x55);
   for (int k = 0; k < 20; k++)
      r.Memory(k, "start", big.data(), big.size());
   const std::string log = r.Copy();
   CHECK(log.size() <= PlayCheckRecorder::kMaxBytes + 64);
   CHECK(Lines(log, 'M').size() == 1);
   CHECK(Lines(log, 'M')[0].find("truncated") != std::string::npos);
}

static void TestCopyWhileTicking()
{
   PlayCheckRecorder r;
   std::atomic<bool> done { false };
   std::thread reader([&] {
      while (!done)
      {
         const std::string log = r.Copy();
         if (!log.empty() && log.back() != '\n')
            g_failed++;
      }
   });
   PcBall b { 3, 450.f, 1000.f, 1.f, 2.f, 0.f, 25.f, 1.f };
   for (int k = 1; k <= 20000; k++)
   {
      PcTick t = Base(k * 10);
      t.balls = &b;
      t.nBalls = 1;
      b.y = (k % 50 < 25) ? 1600.f : 1950.f;
      b.x = (k % 100 < 50) ? 300.f : 700.f;
      r.Tick(t, Tail, nullptr);
      r.SwitchClosed(t.ms, 20, &b, 1);
   }
   done = true;
   reader.join();
   std::ofstream("/tmp/playcheck_recorder_test.log") << r.Copy();
}

int main()
{
   TestUpDrainFellBack();
   TestSteerAndAutoFlip();
   TestPhysicsOnlyOnChange();
   TestPauseShowsInRealTime();
   TestKeysSwitchesMemory();
   TestAddressesOnce();
   TestCap();
   TestCopyWhileTicking();
   printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
   return g_failed ? 1 : 0;
}
