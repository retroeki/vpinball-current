// license:GPLv3+

#include "PlayCheckRecorder.h"

#include <cmath>
#include <cstdio>

namespace
{
// a number as VBScript would print it: whole numbers without a point, others with up to 7 digits
std::string Num(double v)
{
   char b[48];
   if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15)
      snprintf(b, sizeof(b), "%.0f", v);
   else
      snprintf(b, sizeof(b), "%.7g", v);
   return b;
}

std::string Int(double v) { return Num(std::floor(v)); }

// how far a ball's middle is from a flipper's middle line
float Bat(const PcFlipper& f, const PcBall& b)
{
   if (!f.present)
      return 1e30f;
   const float a = f.angleDeg * 3.14159265f / 180.f;
   const float dx = b.x - f.x, dy = b.y - f.y;
   float al = dx * std::sin(a) - dy * std::cos(a);
   if (al < 0.f)
      al = 0.f;
   if (al > f.length)
      al = f.length;
   const float ex = dx - al * std::sin(a), ey = dy + al * std::cos(a);
   return std::sqrt(ex * ex + ey * ey);
}
}

PlayCheckRecorder::PlayCheckRecorder()
{
   m_log.reserve(1u << 16);
   Say("V 2");
}

void PlayCheckRecorder::Say(const std::string& line)
{
   std::lock_guard<std::mutex> lock(m_mutex);
   if (m_capped)
      return;
   if (m_log.size() + line.size() + 1 > kMaxBytes)
   {
      m_capped = true;
      m_log += "M " + std::to_string(m_lastMs) + " truncated\n";
      return;
   }
   m_log += line;
   m_log += '\n';
}

std::string PlayCheckRecorder::Copy() const
{
   std::lock_guard<std::mutex> lock(m_mutex);
   return m_log;
}

size_t PlayCheckRecorder::Size() const
{
   std::lock_guard<std::mutex> lock(m_mutex);
   return m_log.size();
}

bool PlayCheckRecorder::LastRow(uint32_t& ms, std::string& tail) const
{
   std::lock_guard<std::mutex> lock(m_mutex);
   if (!m_haveRow)
      return false;
   ms = m_rowMs;
   tail = m_rowTail;
   return true;
}

void PlayCheckRecorder::SetScoreAddresses(const std::vector<int>& addresses)
{
   m_addresses = addresses;
   if (m_addresses.empty() || m_addressesSaid)
      return;
   m_addressesSaid = true;
   std::string s = "P";
   for (const int a : m_addresses)
      s += ' ' + std::to_string(a);
   Say(s);
}

void PlayCheckRecorder::Start(const PcTick& t)
{
   m_ready = true;
   m_real0 = t.realUs;
   if (t.left.present && t.right.present)
      m_line = t.left.y > t.right.y ? t.left.y : t.right.y;
   else if (t.left.present || t.right.present)
      m_line = t.left.present ? t.left.y : t.right.y;
   else
      m_line = t.bottom - 300.f;
   Say("M 0 script:" + m_where);
   Say("L " + Num(m_line) + ' ' + Num(t.left.present ? t.left.x : 0.f) + ' ' + Num(t.right.present ? t.right.x : 0.f));
}

void PlayCheckRecorder::Tick(const PcTick& t, TailFn tail, void* ctx)
{
   if (!m_ready)
      Start(t);
   const int64_t now = t.ms;
   m_lastMs = t.ms;
   m_ticks++;
   bool live = false, moved = false, old = false;
   int ups = 0;
   for (int k = 0; k < t.nBalls; k++)
   {
      const PcBall& b = t.balls[k];
      const int i = (int)(b.id % kSlots);
      const float v = b.vx * b.vx + b.vy * b.vy + b.vz * b.vz;
      if (v > 0.0025f)
         old = true;
      // a rolling ball always gains or loses a little speed. One that keeps exactly the same speed is being carried.
      if (v > 0.25f && std::fabs(b.vx - m_vx[i]) < 0.0005f && std::fabs(b.vy - m_vy[i]) < 0.0005f)
         m_same[i]++;
      else
         m_same[i] = 0;
      if (m_same[i] > 4)
         m_steer++;
      m_vx[i] = b.vx;
      m_vy[i] = b.vy;
      if (b.y < m_line + 60.f)
         ups++;
      if (v > 0.25f)
         moved = true;
      if (v > 0.25f && b.y < m_line + 60.f)
         live = true;
      // above or below the flippers. A ball that comes back down where it went up was a launch that fell short, not a drain.
      if (m_side[i] == 0)
      {
         m_side[i] = 1;
         m_out[i] = 1;
         if (b.y > m_line)
            m_side[i] = 2;
      }
      if (m_side[i] == 1)
      {
         if (std::fabs(b.x - m_upX[i]) > 80.f)
            m_out[i] = 1;
         if (b.y > m_line + 130.f)
         {
            m_side[i] = 2;
            Say((m_out[i] == 1 ? "D " : "B ") + std::to_string(now) + ' ' + std::to_string(i) + ' ' + Int(b.x));
         }
      }
      else if (b.y < m_line - 100.f)
      {
         m_side[i] = 1;
         m_upX[i] = b.x;
         m_out[i] = 0;
         Say("U " + std::to_string(now) + ' ' + std::to_string(i) + ' ' + Int(b.x));
      }
      if (std::fabs(b.y - m_line) < 200.f)
      {
         float d = Bat(t.left, b);
         const float r = Bat(t.right, b);
         if (r < d)
            d = r;
         if (d < b.radius + 26.f)
         {
            if (m_touch[i] == 0)
               m_cont++;
            m_touch[i] = 1;
         }
         else if (m_touch[i] == 1)
         {
            m_touch[i] = 0;
            if (b.vy < -8.f && now - m_flipAt < 400)
               m_shots++;
         }
      }
   }
   // balls above the flippers, moving or not: one held by a magnet or a lock is still in play
   if (ups != m_above)
   {
      m_above = ups;
      Say("A " + std::to_string(now) + ' ' + std::to_string(ups));
   }
   if (live)
      m_liveT++;
   // a stroke nobody asked for: the flipper leaves its rest although its key was not pressed. One that only stays up too
   // long is not counted, ROMs do that. m_held is 0 while the key is held, else the time it was let go.
   if (t.left.present)
   {
      const float d = std::fabs(t.left.angleDeg - t.left.startAngleDeg);
      if (d < 4.f)
         m_upL = false;
      if (d > 15.f && !m_upL)
      {
         m_upL = true;
         if (m_heldL != 0 && now - m_heldL > 400)
            m_auto++;
      }
      if (t.left.strength > m_strL)
         m_strL = t.left.strength;
   }
   if (t.right.present)
   {
      const float d = std::fabs(t.right.angleDeg - t.right.startAngleDeg);
      if (d < 4.f)
         m_upR = false;
      if (d > 15.f && !m_upR)
      {
         m_upR = true;
         if (m_heldR != 0 && now - m_heldR > 400)
            m_auto++;
      }
      if (t.right.strength > m_strR)
         m_strR = t.right.strength;
   }
   if (moved)
      m_moveT++;
   if (old)
      m_oldT++;
   if (t.ms / 1000 > m_sec)
   {
      m_sec = t.ms / 1000;
      m_tail.clear();
      if (tail)
         tail(ctx, m_tail);
      const uint64_t real = t.realUs >= m_real0 ? (t.realUs - m_real0) / 1000 : 0;
      std::string s = "S " + std::to_string(now) + ' ' + std::to_string(real) + ' ' + std::to_string(t.nBalls) + ' ' + std::to_string(m_ticks) + ' '
         + std::to_string(m_liveT) + ' ' + std::to_string(m_moveT) + ' ' + std::to_string(m_oldT) + ' ' + std::to_string(m_cont) + ' '
         + std::to_string(m_shots) + ' ' + std::to_string(m_auto) + ' ' + std::to_string(m_steer) + ' ' + m_tail;
      Say(s);
      {
         std::lock_guard<std::mutex> lock(m_mutex);
         m_haveRow = true;
         m_rowMs = t.ms;
         m_rowTail = m_tail;
      }
      if (t.nBalls > 0)
      {
         // what the ball and the flippers are really made of right now, written when it changes
         const PcBall& b = t.balls[0];
         const std::string p = Num(t.gravity) + ' ' + Num(t.slopeMin) + ' ' + Num(t.slopeMax) + ' ' + Num(t.left.length) + ' ' + Num(t.right.length) + ' '
            + Int(m_strL) + ' ' + Int(m_strR) + ' ' + Num(b.radius) + ' ' + Num(b.mass) + ' ' + Num(t.difficulty);
         if (p != m_phys)
         {
            m_phys = p;
            Say("G " + std::to_string(now) + ' ' + p);
         }
      }
      m_ticks = m_liveT = m_moveT = m_oldT = m_cont = m_shots = m_auto = m_steer = 0;
   }
}

void PlayCheckRecorder::Key(uint32_t ms, int code, const char* name, bool down)
{
   const std::string n = name ? name : "other";
   if (down && (n == "left" || n == "right"))
      m_flipAt = ms;
   if (n == "left")
      m_heldL = down ? 0 : (int64_t)ms;
   if (n == "right")
      m_heldR = down ? 0 : (int64_t)ms;
   Say("K " + std::to_string(ms) + ' ' + std::to_string(code) + ' ' + n + ' ' + (down ? '1' : '0'));
}

void PlayCheckRecorder::SwitchClosed(uint32_t ms, int sw, const PcBall* balls, int n)
{
   if (!m_ready || n <= 0)
      return;
   std::string s = "W " + std::to_string(ms) + ' ' + std::to_string(sw);
   for (int k = 0; k < n; k++)
      s += ' ' + Int(balls[k].x) + ' ' + Int(balls[k].y);
   Say(s);
}

void PlayCheckRecorder::Memory(uint32_t ms, const char* tag, const uint8_t* bytes, size_t n)
{
   if (!bytes || n == 0)
      return;
   static const char* hex = "0123456789ABCDEF";
   std::string s = "N " + std::to_string(ms) + ' ' + tag + ' ';
   s.reserve(s.size() + 2 * n);
   for (size_t i = 0; i < n; i++)
   {
      s += hex[bytes[i] >> 4];
      s += hex[bytes[i] & 15];
   }
   Say(s);
}

void PlayCheckRecorder::Mark(uint32_t ms, const std::string& text) { Say("M " + std::to_string(ms) + ' ' + text); }
