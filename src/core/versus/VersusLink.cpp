// license:GPLv3+

#include "core/stdafx.h"

#include "VersusLink.h"
#include "VersusButtons.h"

#include "core/VPXPluginAPIImpl.h"
#include "plugins/MsgPluginManager.h"
#include "parts/bumper.h"
#include "parts/kicker.h"
#include "parts/light.h"
#include "physics/collideex.h"
#include "physics/hitball.h"
#include "physics/hitflipper.h"
#include "renderer/RenderDevice.h"
#include "renderer/Renderer.h"
#include "renderer/Texture.h"
#include "math/ModelViewProj.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

VersusLink *g_versus = nullptr;
std::atomic<bool> VersusLink::s_on { false };
std::atomic<uint32_t> VersusLink::s_effects { 0 };
std::atomic<float> VersusLink::s_roomTop { 0.f }, VersusLink::s_roomBottom { 1.f };
std::mutex VersusLink::s_life;

namespace
{
constexpr uint32_t SNAPSHOT_MS = 33;
constexpr uint32_t LAYOUT_AT_MS = 1500;   // the table's script has set itself up by then
constexpr float BALL_RADIUS = 25.f;
constexpr float CUT_Z = 25.f;             // the height of a ball's middle on the playfield
constexpr size_t MAX_WALLS = 12000;
constexpr size_t MAX_LAMPS = 400;
constexpr unsigned int PICTURE_HEIGHT = 1024;
// The engine's own clocks, msec() and the table's, both begin again when the table has loaded
uint32_t SteadyMs() { return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

constexpr const char *CAPTURE_PHOTO = "__versus_photo__";
constexpr const char *CAPTURE_DEPTH = "__versus_depth__";
constexpr const char *CAPTURE_BALL = "__versus_ball__";
constexpr int MAX_PHOTOS = 4;             // a table may start in the dark: tried again
constexpr uint32_t AGAIN_MS = 2000;
constexpr int MAX_DEPTHS = 2;             // the same for the distances, when they did not come
constexpr float DARK = 30.f;              // of 255, the mean of a photo
constexpr int MAX_BALL = 96;              // pixels, the side of the ball's photo
constexpr float BOX_Z = 100.f;            // what counts as the table: up to where a ball on a low ramp is
constexpr float ABOVE_FOV = 20.f;         // from far away: what is high hardly leans outwards
constexpr int NEW_FRAMES = 4;             // until the picture on the screen is from where the camera is now

struct CutWall
{
   int x1, y1, x2, y2, kind; // kind: 0 plain, 1 target, 2 slingshot
   bool operator<(const CutWall &o) const { return std::tie(x1, y1, x2, y2) < std::tie(o.x1, o.y1, o.x2, o.y2); }
   bool Same(const CutWall &o) const { return x1 == o.x1 && y1 == o.y1 && x2 == o.x2 && y2 == o.y2; }
   int64_t Length2() const { return (int64_t)(x2 - x1) * (x2 - x1) + (int64_t)(y2 - y1) * (y2 - y1); }
};

// Scripts name the wall or mesh of a target after its switch: sw41, sw41p, Sw_12
bool NamedAsSwitch(const std::string &name)
{
   if (name.size() < 3 || (name[0] | 32) != 's' || (name[1] | 32) != 'w')
      return false;
   const size_t i = name[2] == '_' ? 3 : 2;
   return i < name.size() && name[i] >= '0' && name[i] <= '9';
}

// What a hit is worth, in hundredths. An attack costs 4000.
uint32_t PowerOf(const IEditable *part)
{
   switch (part->GetItemType())
   {
   case eItemBumper: return 60;
   case eItemSpinner: return 50;
   case eItemTrigger: return 150;
   case eItemKicker: return 500;
   case eItemHitTarget: return 400;
   case eItemSurface:
   case eItemPrimitive: return NamedAsSwitch(part->GetName()) ? 300 : 0;
   default: return 0;
   }
}

void Put16(std::vector<uint8_t> &v, uint32_t x)
{
   v.push_back((uint8_t)x);
   v.push_back((uint8_t)(x >> 8));
}
void Put32(std::vector<uint8_t> &v, uint32_t x)
{
   Put16(v, x & 0xFFFF);
   Put16(v, x >> 16);
}
uint32_t Scaled(float v, float from, float size)
{
   const float k = size > 0.f ? (v - from) / size : 0.f;
   return (uint32_t)(std::clamp(k, 0.f, 1.f) * 65535.f);
}
void AppendF(std::string &s, const char *fmt, ...)
{
   char b[256];
   va_list a;
   va_start(a, fmt);
   const int n = vsnprintf(b, sizeof(b), fmt, a);
   va_end(a);
   if (n > 0)
      s.append(b, std::min((size_t)n, sizeof(b) - 1));
}

float Along(const float row[4], const float p[3]) { return row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3]; }

// From where to where a ball reaches on one axis of a photo. row and w: two rows of the view, p: the ball's middle.
bool Span(const float row[4], const float w[4], const float p[3], float radius, float &from, float &to)
{
   const auto dot = [](const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
   const float r2 = radius * radius, x = Along(row, p), d = Along(w, p);
   const float a = d * d - r2 * dot(w, w), b = x * d - r2 * dot(row, w), c = x * x - r2 * dot(row, row);
   const float root = b * b - a * c;
   if (d <= 0.f || a <= 0.f || root < 0.f)
      return false;
   from = (b - sqrtf(root)) / a;
   to = (b + sqrtf(root)) / a;
   return true;
}
}

VersusLink::VersusLink(Player *player)
   : m_player(player)
{
   const FRect3D b = player->m_ptable->GetBoundingBox();
   m_left = b.left;
   m_top = b.top;
   m_width = std::max(1.f, b.right - b.left);
   m_height = std::max(1.f, b.bottom - b.top);
   m_roomTop = s_roomTop.load();
   m_roomBottom = s_roomBottom.load();
   m_effects.store(s_effects.load());
   player->m_renderer->DisableStaticPrePass(true); // the camera is above the table first, see Look
   PLOGI << "Versus: on, table " << m_width << " x " << m_height;
}

void VersusLink::Create(Player *player)
{
   if (!IsOn())
      return;
   VersusLink *const link = new VersusLink(player);
   std::lock_guard<std::mutex> lock(s_life);
   g_versus = link;
}

void VersusLink::Destroy()
{
   std::lock_guard<std::mutex> lock(s_life);
   delete g_versus;
   g_versus = nullptr;
}

void VersusLink::OnPhysicsCycle()
{
   const uint32_t ms = m_player->m_time_msec;
   if (ms < m_lastMs) // the table has loaded, and its clock begins again
   {
      m_nextSnapshotMs = m_nextBallMs = m_nextShakeMs = 0;
      m_shootAt = std::min(m_shootAt, ms + 250);
      m_lastHitMs.clear();
   }
   m_lastMs = ms;
   const float top = s_roomTop.load(), bottom = s_roomBottom.load();
   if (top != m_roomTop || bottom != m_roomBottom)
   {
      m_roomTop = top;
      m_roomBottom = bottom;
      if (!m_above)
         Look();
   }
   if (!m_layoutBuilt && ms >= LAYOUT_AT_MS)
   {
      m_layoutBuilt = true;
      BuildLayout();
   }
   if (m_layoutBuilt && m_shoot != Shoot::DONE)
      Photograph(ms);
   Attacks(ms);
   if (ms >= m_nextBallMs)
   {
      m_nextBallMs = ms + 1000;
      ReadBallNumber();
   }
   if (m_layoutBuilt && ms >= m_nextSnapshotMs)
   {
      m_nextSnapshotMs = ms + SNAPSHOT_MS;
      TakeSnapshot(ms);
   }
}

VersusLink::GameScores VersusLink::ReadGameScores()
{
   GameScores game {};
   const MsgPluginAPI &msgApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   const unsigned int id = msgApi.GetMsgID("VPINBALL", "GET_SCORES");
   msgApi.BroadcastMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), id, &game);
   msgApi.ReleaseMsgID(id);
   return game;
}

void VersusLink::ReadBallNumber()
{
   if (const GameScores game = ReadGameScores(); game.count > 0)
   {
      m_ballNumber.store(game.ball, std::memory_order_relaxed);
      return;
   }
   const CodeViewer *const code = m_player->m_ptable->m_pcv;
   if (!code || !code->m_pScript)
      return;
   IDispatch *script = nullptr;
   if (FAILED(code->m_pScript->GetScriptDispatch(nullptr, &script)) || !script)
      return;
   m_ballNumber.store(m_scriptBall.Read(script), std::memory_order_relaxed);
   script->Release();
}

int VersusLink::BallNumber()
{
   std::lock_guard<std::mutex> lock(s_life);
   return g_versus ? g_versus->m_ballNumber.load(std::memory_order_relaxed) : 0;
}

void VersusLink::OnHit(const IEditable *part, const HitBall *ball)
{
   if (!part || !m_layoutBuilt)
      return;
   // The trough, the drain and the shooter lane move the ball about by themselves: that earns nothing
   if (ball && m_playBottom > 0.f)
   {
      const Vertex3Ds &p = ball->m_d.m_pos;
      if (p.y > m_playBottom || p.z < -20.f || (p.x > m_laneLeft && p.y > m_playBottom - 450.f))
         return;
   }
   const uint32_t power = PowerOf(part);
   if (power == 0)
      return;
   const uint32_t ms = m_player->m_time_msec;
   const uint32_t wait = part->GetItemType() == eItemSpinner ? 60 : 300;
   const auto it = m_lastHitMs.find(part);
   if (it != m_lastHitMs.end() && ms - it->second < wait)
      return;
   m_lastHitMs[part] = ms;
   m_power += power;
   m_shots++;
}

unsigned int VersusLink::FlipperAction(unsigned int action, unsigned int other, bool pressed)
{
   // A button that is let go must end what it began, also when the attack started or ended in between
   if (pressed)
   {
      m_played = true;
      const unsigned int as = (m_effects.load(std::memory_order_relaxed) & SWAP) ? other : action;
      m_pressedAs[action] = as;
      return as;
   }
   const auto it = m_pressedAs.find(action);
   if (it == m_pressedAs.end())
      return action;
   const unsigned int as = it->second;
   m_pressedAs.erase(it);
   return as;
}

bool VersusLink::Holds(unsigned int action, bool pressed, bool flipper)
{
   const InputManager &input = m_player->m_pininput;
   if (!flipper && action != input.GetStartActionId() && action != input.GetLaunchBallActionId() && action != input.GetLockbarActionId())
      return false;
   if (pressed)
   {
      if (!VersusButtonWaits(flipper, Holding(), m_shoot >= Shoot::BACK, m_photos, m_shoot == Shoot::WAIT))
      {
         m_played = true;
         return false;
      }
      m_held.push_back(action);
      return true;
   }
   return std::erase(m_held, action) > 0; // of a press the script did not get
}

void VersusLink::Attacks(uint32_t ms)
{
   const uint32_t on = m_effects.load(std::memory_order_relaxed);
   if ((on & PULL) && m_drainY > 0.f)
   {
      // 1.1 times the pull of the table's slope, fading out with distance
      const float reach = m_height * 0.26f;
      const float strength = 1.1f * fabsf(m_player->m_physics->GetGravity().y) * (float)PHYS_FACTOR;
      for (HitBall *const ball : m_player->m_vball)
      {
         if (ball->m_d.m_lockedInKicker || ball->m_d.m_pos.z < 0.f || ball->m_d.m_pos.z > 80.f || ball->m_d.m_pos.y > m_drainY)
            continue;
         const float dx = m_drainX - ball->m_d.m_pos.x, dy = m_drainY - ball->m_d.m_pos.y;
         const float d = sqrtf(dx * dx + dy * dy);
         if (d < 1.f || d > reach)
            continue;
         const float k = strength * (1.f - 0.5f * d / reach) / d;
         ball->m_d.m_vel.x += dx * k;
         ball->m_d.m_vel.y += dy * k;
      }
   }
   if ((on & SHAKE) && ms >= m_nextShakeMs)
   {
      m_nextShakeMs = ms + 400;
      m_shakeSeed ^= m_shakeSeed << 13;
      m_shakeSeed ^= m_shakeSeed >> 17;
      m_shakeSeed ^= m_shakeSeed << 5;
      m_player->m_physics->Nudge((float)(m_shakeSeed % 360u), 2.f);
   }
}

void VersusLink::TakeSnapshot(uint32_t ms)
{
   std::vector<uint8_t> &s = m_scratch;
   s.clear();
   s.push_back(1);
   Put32(s, ms);
   Put32(s, m_power);
   Put16(s, m_shots);

   const size_t countAt = s.size();
   s.push_back(0);
   for (const HitBall *const ball : m_player->m_vball)
   {
      if (s[countAt] >= 12)
         break;
      const Vertex3Ds &p = ball->m_d.m_pos;
      if (p.z < -20.f || IsToy(ball)) // waiting in a trough below the playfield
         continue;
      auto it = m_ballIds.find(ball);
      if (it == m_ballIds.end())
         it = m_ballIds.emplace(ball, m_nextBallId++).first;
      s.push_back(it->second);
      Put16(s, Scaled(p.x, m_left, m_width));
      Put16(s, Scaled(p.y, m_top, m_height));
      s.push_back((uint8_t)std::clamp(p.z * 0.5f, 0.f, 255.f));
      s[countAt]++;
   }

   const std::vector<HitFlipper *> &flippers = m_player->m_physics->GetFlippers();
   const size_t nFlippers = std::min(flippers.size(), (size_t)16);
   s.push_back((uint8_t)nFlippers);
   for (size_t i = 0; i < nFlippers; i++)
   {
      const FlipperMoverObject &f = flippers[i]->m_flipperMover;
      const float swing = f.m_angleEnd - f.m_angleStart;
      s.push_back((uint8_t)(std::clamp(fabsf(swing) > 1e-4f ? (f.m_angleCur - f.m_angleStart) / swing : 0.f, 0.f, 1.f) * 255.f));
   }

   Put16(s, (uint32_t)m_lamps.size());
   uint8_t bits = 0;
   for (size_t i = 0; i < m_lamps.size(); i++)
   {
      const Light *const l = m_lamps[i];
      if (l->m_currentIntensity > 0.15f * std::max(l->m_d.m_intensity, 0.01f) && l->m_d.m_intensity_scale > 0.1f)
         bits |= (uint8_t)(1u << (i & 7));
      if ((i & 7) == 7 || i + 1 == m_lamps.size())
      {
         s.push_back(bits);
         bits = 0;
      }
   }

   std::lock_guard<std::mutex> lock(m_mutex);
   m_snapshot = s;
}

void VersusLink::BuildLayout()
{
   std::string j;
   j.reserve(256 * 1024);
   AppendF(j, "{\"v\":1,\"w\":%d,\"h\":%d,\"slope\":%.4f", (int)m_width, (int)m_height, fabsf(m_player->m_physics->GetGravity().y));

   // Flippers, in the order of the snapshot. Angles are VPX's: degrees, 0 points up the table, clockwise.
   const std::vector<HitFlipper *> &flippers = m_player->m_physics->GetFlippers();
   const size_t nFlippers = std::min(flippers.size(), (size_t)16);
   j += ",\"flippers\":[";
   const FlipperMoverObject *low[2] = { nullptr, nullptr };
   for (size_t i = 0; i < nFlippers; i++)
   {
      const FlipperMoverObject &f = flippers[i]->m_flipperMover;
      const Vertex2D &c = f.m_hitcircleBase.center;
      AppendF(j, "%s[%d,%d,%d,%d,%d,%.1f,%.1f,%d,%d]", i ? "," : "", (int)(c.x - m_left), (int)(c.y - m_top), (int)f.m_flipperradius, (int)f.m_hitcircleBase.radius, (int)f.m_endradius,
         RADTOANG(f.m_angleStart), RADTOANG(f.m_angleEnd), (int)f.m_hitcircleBase.m_hitBBox.zlow, (int)f.m_hitcircleBase.m_hitBBox.zhigh);
      if (f.m_flipperradius < 40.f) // a flipper used as a gate or a toy
         continue;
      if (!low[0] || c.y > low[0]->m_hitcircleBase.center.y)
      {
         low[1] = low[0];
         low[0] = &f;
      }
      else if (!low[1] || c.y > low[1]->m_hitcircleBase.center.y)
         low[1] = &f;
   }
   j += ']';
   m_drainX = m_left + m_width * 0.5f;
   m_drainY = 0.f;
   if (low[0] && low[1])
   {
      m_drainX = 0.5f * (low[0]->m_hitcircleBase.center.x + low[1]->m_hitcircleBase.center.x);
      m_drainY = low[0]->m_hitcircleBase.center.y + 90.f;
      m_playBottom = low[0]->m_hitcircleBase.center.y;
      m_laneLeft = std::max(low[0]->m_hitcircleBase.center.x, low[1]->m_hitcircleBase.center.x) + 150.f;
   }
   AppendF(j, ",\"drain\":[%d,%d]", (int)(m_drainX - m_left), (int)(m_drainY > 0.f ? m_drainY - m_top : m_height * 0.93f));

   // Lamps, bumpers and holes
   std::string bumpers, holes;
   j += ",\"lamps\":[";
   for (const IEditable *const part : m_player->m_ptable->m_vedit)
   {
      if (part->m_backglass)
         continue;
      switch (part->GetItemType())
      {
      case eItemLight:
      {
         const Light *const l = static_cast<const Light *>(part);
         const Vertex2D &c = l->m_d.m_vCenter;
         if (m_lamps.size() >= MAX_LAMPS || l->m_d.m_falloff > 160.f || c.x < m_left || c.x > m_left + m_width || c.y < m_top || c.y > m_top + m_height)
            break;
         const COLORREF rgb = l->m_d.m_color;
         AppendF(j, "%s[%d,%d,%d,%u]", m_lamps.empty() ? "" : ",", (int)(c.x - m_left), (int)(c.y - m_top), (int)l->m_d.m_falloff, ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF));
         m_lamps.push_back(l);
         break;
      }
      case eItemBumper:
      {
         const Bumper *const b = static_cast<const Bumper *>(part);
         AppendF(bumpers, "%s[%d,%d,%d]", bumpers.empty() ? "" : ",", (int)(b->m_d.m_vCenter.x - m_left), (int)(b->m_d.m_vCenter.y - m_top), (int)b->m_d.m_radius);
         break;
      }
      case eItemKicker:
      {
         const Kicker *const k = static_cast<const Kicker *>(part);
         if (k->m_d.m_enabled)
            AppendF(holes, "%s[%d,%d,%d]", holes.empty() ? "" : ",", (int)(k->m_d.m_vCenter.x - m_left), (int)(k->m_d.m_vCenter.y - m_top), (int)k->m_d.m_radius);
         break;
      }
      default: break;
      }
   }
   j += "],\"bumpers\":[" + bumpers + "],\"holes\":[" + holes + ']';

   // Everything a ball on the playfield bumps into, cut at the height of its middle
   std::vector<CutWall> walls;
   std::string posts;
   for (const HitObject *const o : m_player->m_physics->GetHitObjects())
   {
      if (!o->m_enabled || !o->m_editable)
         continue;
      const ItemTypeEnum type = o->m_editable->GetItemType();
      if (type == eItemTrigger || type == eItemKicker || type == eItemGate || type == eItemSpinner || type == eItemFlipper || type == eItemPlunger || type == eItemBumper)
         continue;
      const int kind = type == eItemHitTarget || NamedAsSwitch(o->m_editable->GetName()) ? 1 : 0;
      switch (o->GetType())
      {
      case eLineSeg:
      case eLineSegSlingshot:
      {
         const LineSeg *const l = static_cast<const LineSeg *>(o);
         if (l->m_hitBBox.zlow <= CUT_Z && l->m_hitBBox.zhigh >= CUT_Z)
            walls.push_back({ (int)(l->v1.x - m_left), (int)(l->v1.y - m_top), (int)(l->v2.x - m_left), (int)(l->v2.y - m_top), o->GetType() == eLineSegSlingshot ? 2 : kind });
         break;
      }
      case eCircle:
      {
         const HitCircle *const c = static_cast<const HitCircle *>(o);
         if (c->m_hitBBox.zlow <= CUT_Z && c->m_hitBBox.zhigh >= CUT_Z && posts.size() < 32768)
            AppendF(posts, "%s[%d,%d,%d]", posts.empty() ? "" : ",", (int)(c->center.x - m_left), (int)(c->center.y - m_top), (int)c->radius);
         break;
      }
      case eTriangle:
      {
         const HitTriangle *const t = static_cast<const HitTriangle *>(o);
         const float n = t->m_normal.Length();
         if (n < 1e-6f || fabsf(t->m_normal.z) > 0.6f * n) // the floor of a ramp: a ball rolls up it
            break;
         Vertex2D cut[3];
         int nCut = 0;
         for (int i = 0; i < 3; i++)
         {
            const Vertex3Ds &a = t->m_rgv[i], &b = t->m_rgv[(i + 1) % 3];
            if ((a.z < CUT_Z) == (b.z < CUT_Z))
               continue;
            const float k = (CUT_Z - a.z) / (b.z - a.z);
            cut[nCut++] = Vertex2D(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k);
         }
         if (nCut == 2)
            walls.push_back({ (int)(cut[0].x - m_left), (int)(cut[0].y - m_top), (int)(cut[1].x - m_left), (int)(cut[1].y - m_top), kind });
         break;
      }
      default: break;
      }
   }
   for (CutWall &w : walls)
      if (std::tie(w.x2, w.y2) < std::tie(w.x1, w.y1))
      {
         std::swap(w.x1, w.x2);
         std::swap(w.y1, w.y2);
      }
   std::sort(walls.begin(), walls.end());
   walls.erase(std::unique(walls.begin(), walls.end(), [](const CutWall &a, const CutWall &b) { return a.Same(b); }), walls.end());
   std::erase_if(walls, [](const CutWall &w) { return w.Length2() < 4; });
   if (walls.size() > MAX_WALLS)
   {
      std::nth_element(walls.begin(), walls.begin() + MAX_WALLS, walls.end(), [](const CutWall &a, const CutWall &b) { return a.Length2() > b.Length2(); });
      walls.resize(MAX_WALLS);
   }
   j += ",\"posts\":[" + posts + "],\"walls\":[";
   bool first = true;
   for (const CutWall &w : walls)
   {
      AppendF(j, "%s%d,%d,%d,%d,%d", first ? "" : ",", w.x1, w.y1, w.x2, w.y2, w.kind);
      first = false;
   }
   j += "]}";

   PLOGI << "Versus: layout with " << nFlippers << " flippers, " << m_lamps.size() << " lamps, " << walls.size() << " walls, " << j.size() / 1024 << " KB";
   std::lock_guard<std::mutex> lock(m_mutex);
   m_layout = std::move(j);
}

bool VersusLink::BallsRest() const
{
   return std::ranges::all_of(m_player->m_vball, [](const HitBall *const b) { return b->m_d.m_vel.LengthSquared() < 0.0025f; });
}

// The photos are taken before anybody plays: the score display is left out of a few frames, and the flippers go up once.
void VersusLink::Photograph(uint32_t ms)
{
   const int frame = m_frame.load(std::memory_order_acquire);
   if ((m_effects.load(std::memory_order_relaxed) & SEEN) && m_shoot < Shoot::BACK) // the best so far has to do
   {
      EndPhoto(false, ms);
      return;
   }
   switch (m_shoot)
   {
   case Shoot::WAIT:
      if (m_photos > 0 && m_played) // somebody plays
         EndPhoto(false, ms);
      else if (m_frames >= NEW_FRAMES && ms >= m_shootAt && (BallsRest() || ms >= m_shootAt + 1500))
      {
         m_hideBalls = true;
         m_photos++;
         m_ball.clear();
         if (!m_depth.empty() || m_depths >= MAX_DEPTHS)
            TakeDown();
         else
         {
            m_depths++;
            m_shoot = Shoot::DEPTH;
            AskForFrame();
         }
      }
      break;

   case Shoot::DEPTH:
      if (frame == ARRIVED)
      {
         m_depth = std::move(m_frameDepth);
         m_depthW = m_frameW;
         m_depthH = m_frameH;
         m_depthNear = m_frameNear;
         m_depthStep = m_frameStep;
         memcpy(m_depthView, m_frameView, sizeof(m_depthView));
         TakeDown();
      }
      else if (frame == FAILED || AskedFor() > 1500)
      {
         PLOGE << "Versus: no distances" << (frame == FAILED ? "" : ", they took too long");
         TakeDown();
      }
      break;

   case Shoot::BALL:
      if (frame == ARRIVED || frame == FAILED || AskedFor() > 1500)
      {
         if (frame == ARRIVED && BallShows())
            m_ball = std::move(m_frameBall);
         else
            PLOGE << "Versus: no photo of the ball";
         m_posing = nullptr;
         Rise(ms);
      }
      break;

   case Shoot::DOWN:
   case Shoot::UP:
      HoldFlippers();
      if (frame == FAILED || (frame != ARRIVED && AskedFor() > 3000))
      {
         PLOGE << "Versus: no photo, flippers " << (m_shoot == Shoot::UP ? "up" : "down") << (frame == FAILED ? "" : ", it took too long");
         EndPhoto(false, ms);
      }
      else if (frame == ARRIVED && m_shoot == Shoot::DOWN)
      {
         m_down = m_framePixels;
         if (m_hideBalls && DepthFits() && FindPose())
         {
            m_shoot = Shoot::BALL;
            AskForFrame();
         }
         else
            Rise(ms);
      }
      else if (frame == ARRIVED)
         EndPhoto(m_down.size() == m_framePixels.size(), ms);
      break;

   case Shoot::RISE:
      HoldFlippers();
      if (ms >= m_shootAt)
      {
         m_shoot = Shoot::UP;
         AskForFrame();
      }
      break;

   case Shoot::BACK:
      if (m_frames >= NEW_FRAMES)
      {
         m_shoot = Shoot::DONE;
         std::lock_guard<std::mutex> lock(m_mutex);
         m_framePixels = {};
         if (m_light < 0.f)
            BuildPicture();
         m_pictureDone = true; // the app takes the loading screen away now
         m_pictureMore = 0;
      }
      break;

   case Shoot::DONE: break;
   }
}

void VersusLink::AskForFrame()
{
   m_askedAt = SteadyMs();
   m_frameCamera = m_camera;
   m_frameName = m_shoot == Shoot::DEPTH ? CAPTURE_DEPTH : m_shoot == Shoot::BALL ? CAPTURE_BALL : CAPTURE_PHOTO;
   m_frame.store(ASKED, std::memory_order_release);
   // comes some frames later: by then those without the score display are through
   m_player->m_renderer->m_renderDevice->CaptureScreenshot(m_frameName,
      [](bool good)
      {
         if (!good && g_versus)
            g_versus->m_frame.store(FAILED, std::memory_order_release);
      });
}

uint32_t VersusLink::AskedFor() const { return SteadyMs() - m_askedAt; }

void VersusLink::TakeDown()
{
   m_shoot = Shoot::DOWN;
   AskForFrame();
}

void VersusLink::Rise(uint32_t ms)
{
   if (!m_played)
      RaiseFlippers(true);
   m_shoot = Shoot::RISE;
   m_shootAt = ms + 250; // up in 50; scripts move the meshes after them
}

// The distances are of the same picture as the newest photo
bool VersusLink::DepthFits() const
{
   if (m_depth.empty() || m_depthW != m_frameW || m_depthH != m_frameH)
      return false;
   for (int i = 0; i < 12; i++)
      if (fabsf(m_depthView[i] - m_frameView[i]) > 1e-4f * std::max(1.f, fabsf(m_frameView[i])))
         return false;
   return true;
}

// A place in the lower half of the playfield where nothing is in front of a ball or touches it
bool VersusLink::FindPose()
{
   m_posing = nullptr;
   const HitBall *shown = nullptr;
   for (const HitBall *const b : m_player->m_vball)
      if (b->m_pBall && b->m_pBall->m_d.m_visible && !IsToy(b) && (!shown || fabsf(b->m_d.m_radius - BALL_RADIUS) < fabsf(shown->m_d.m_radius - BALL_RADIUS)))
         shown = b;
   if (!shown)
   {
      PLOGI << "Versus: the table has no ball yet";
      return false;
   }
   const float r = shown->m_d.m_radius;
   const float *const u = m_depthView, *const v = m_depthView + 4, *const w = m_depthView + 8;
   const float k = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
   const auto clear = [&](const float p[3])
   {
      float l, t, right, b;
      if (!Span(u, w, p, r * 1.3f, l, right) || !Span(v, w, p, r * 1.3f, t, b) || l < 0.f || t < 0.f || right >= 1.f || b >= 1.f)
         return false;
      const float nearest = Along(w, p) - 0.3f * r * k;
      for (int y = (int)(t * (float)m_depthH); y <= (int)(b * (float)m_depthH) && y < m_depthH; y++)
         for (int x = (int)(l * (float)m_depthW); x <= (int)(right * (float)m_depthW) && x < m_depthW; x++)
         {
            const uint16_t d = m_depth[(size_t)y * m_depthW + x];
            if (d == 0 || m_depthNear + (float)(d - 1) * m_depthStep < nearest)
               return false;
         }
      return true;
   };
   float best = FLT_MAX;
   for (int j = 0; j <= 24; j++)
      for (int i = 0; i <= 24; i++)
      {
         const float fx = 0.2f + 0.6f * (float)i / 24.f, fy = 0.35f + 0.45f * (float)j / 24.f;
         const float p[3] = { fx * m_width, fy * m_height, r };
         const float off = (fx - 0.5f) * (fx - 0.5f) + (fy - 0.62f) * (fy - 0.62f);
         if (off < best && clear(p))
         {
            best = off;
            m_pose = Vertex3Ds(m_left + p[0], m_top + p[1], r);
         }
      }
   if (best == FLT_MAX)
   {
      PLOGI << "Versus: no free place for the ball's photo";
      return false;
   }
   m_poseRadius = r;
   m_posing = shown;
   return true;
}

// Scripts use tiny balls for other things, like the bubble of a spirit level
bool VersusLink::IsToy(const HitBall *ball) { return ball->m_d.m_radius < 0.6f * BALL_RADIUS; }

bool VersusLink::Hides(const HitBall *ball) const { return Photographing() && m_hideBalls && !IsToy(ball); }

bool VersusLink::Poses(const HitBall *ball, Vertex3Ds &where) const
{
   if (m_shoot != Shoot::BALL || ball != m_posing)
      return false;
   where = m_pose;
   return true;
}

// The ball is in the newest photo: there it differs from the one before
bool VersusLink::BallShows() const
{
   const float p[3] = { m_pose.x - m_left, m_pose.y - m_top, m_pose.z };
   float l, t, r, b;
   if (m_frameBall.empty() || m_framePixels.size() != m_down.size() || !DepthFits() || !Span(m_frameView, m_frameView + 8, p, m_poseRadius * 0.8f, l, r)
      || !Span(m_frameView + 4, m_frameView + 8, p, m_poseRadius * 0.8f, t, b))
      return false;
   uint32_t sum = 0, n = 0;
   for (int y = std::max(0, (int)(t * (float)m_frameH)); y <= (int)(b * (float)m_frameH) && y < m_frameH; y++)
      for (int x = std::max(0, (int)(l * (float)m_frameW)); x <= (int)(r * (float)m_frameW) && x < m_frameW; x++)
      {
         const uint32_t now = m_framePixels[(size_t)y * m_frameW + x], before = m_down[(size_t)y * m_frameW + x];
         for (int c = 0; c < 24; c += 8)
            sum += (uint32_t)std::abs((int)((now >> c) & 0xFF) - (int)((before >> c) & 0xFF));
         n += 3;
      }
   return n > 0 && sum > n * 6;
}

void VersusLink::EndPhoto(bool good, uint32_t ms)
{
   if (good)
   {
      float least = m_raised.empty() ? 0.f : 1.f;
      for (const HitFlipper *const f : m_raised)
         least = std::min(least, f->m_flipperMover.GetStrokeRatio());
      size_t changed = 0;
      for (size_t i = 0; i < m_down.size(); i++)
         for (int c = 0; c < 24; c += 8)
            if (std::abs((int)((m_down[i] >> c) & 0xFF) - (int)((m_framePixels[i] >> c) & 0xFF)) > 24)
            {
               changed++;
               break;
            }
      PLOGI << "Versus: " << m_raised.size() << " flippers raised, " << (int)lroundf(least * 100.f) << "% up, " << changed << " pixels changed" << (m_played ? ", somebody plays" : "");
      good = VersusPhotoCounts(m_played, m_light >= 0.f);
   }
   RaiseFlippers(false);
   m_posing = nullptr;
   {
      std::lock_guard<std::mutex> life(s_life); // a frame that comes too late is either through or not taken
      m_frame.store(NOTHING, std::memory_order_release);
   }
   float light = 0.f;
   if (good)
   {
      uint64_t sum = 0;
      for (const uint32_t p : m_down)
         sum += ((p >> 16) & 0xFF) * 77 + ((p >> 8) & 0xFF) * 151 + (p & 0xFF) * 28;
      light = (float)(sum >> 8) / (float)m_down.size();
      const bool deep = DepthFits();
      if (!deep)
         m_depth.clear(); // they are of another view: asked for again
      // One with distances is worth a little light, but not a table in the dark
      if (m_light < 0.f || (deep == m_deep ? light > m_light : deep ? light > 0.8f * m_light : m_light < DARK && light >= DARK))
      {
         m_light = light;
         m_deep = deep;
         std::lock_guard<std::mutex> lock(m_mutex);
         m_picture = std::move(m_down);
         m_picture.insert(m_picture.end(), m_framePixels.begin(), m_framePixels.end());
         m_pictureW = m_frameW;
         m_pictureH = m_frameH * 2;
         memcpy(m_view, m_frameView, sizeof(m_view));
         m_pictureDepth = deep ? m_depth : std::vector<uint16_t> {};
         m_pictureBall = std::move(m_ball);
         m_pictureRound = m_player->m_renderer->m_ballAntiStretch;
         PLOGI << "Versus: distances " << (m_pictureDepth.empty() ? "none" : "from ") << m_depthNear << " by " << m_depthStep << ", ball " << (int)lround(sqrt((double)m_pictureBall.size()));
      }
      PLOGI << "Versus: photo " << m_photos << ", " << m_frameW << " x " << m_frameH << ", light " << light;
   }
   m_down.clear();
   if ((m_light < DARK || (!m_deep && m_depths < MAX_DEPTHS)) && m_photos < MAX_PHOTOS && !m_played && !(m_effects.load(std::memory_order_relaxed) & SEEN))
   {
      m_shoot = Shoot::WAIT;
      m_shootAt = ms + AGAIN_MS;
      std::lock_guard<std::mutex> lock(m_mutex);
      m_pictureDone = m_light >= 0.f;
      m_pictureMore = m_photos;
      return;
   }
   m_shoot = Shoot::BACK;
   m_above = false;
   m_player->m_renderer->DisableStaticPrePass(false);
   Look();
}

// The camera has moved. What never changes on a table is drawn once and kept, over a second of work: from above, for a
// few photos, all of it is drawn in every frame instead.
void VersusLink::Look()
{
   m_frames = 0;
   m_player->m_renderer->InitLayout();
   m_player->m_renderer->InvalidateStaticPrepass();
}

ViewSetup VersusLink::View(const ViewSetup &own, float aspect)
{
   m_inRoom = !m_above && aspect < 1.f && m_roomTop > 0.f;
   if (m_above)
      return FromAbove(aspect);
   if (!m_inRoom)
      return own;
   const float now[3] = { aspect, m_roomTop, m_roomBottom };
   static_assert(std::is_trivially_copyable_v<ViewSetup>);
   if (memcmp(now, m_viewFor, sizeof(now)) != 0 || memcmp(&own, &m_ownView, sizeof(own)) != 0)
   {
      memcpy(m_viewFor, now, sizeof(now));
      m_ownView = own;
      m_roomView = InRoom(own, aspect);
   }
   return m_roomView;
}

// Straight down onto its middle; all of the table is in the picture.
ViewSetup VersusLink::FromAbove(float aspect) const
{
   const float right = m_player->m_ptable->m_right, bottom = m_player->m_ptable->m_bottom;
   ViewSetup v;
   v.mMode = VLM_CAMERA;
   v.mFOV = ABOVE_FOV;
   v.mViewX = m_left + 0.5f * m_width - 0.5f * right;
   v.mViewY = m_top + 0.5f * m_height - bottom;
   v.mViewZ = BOX_Z + 0.505f * std::max(m_height, m_width / aspect) / tanf(ANGTORAD(0.5f * ABOVE_FOV));
   v.mLookAt = -100.f * v.mViewY / bottom;
   return v;
}

// The player's view, looking down steeper or flatter: as wide as the screen the table is then as high as its room.
ViewSetup VersusLink::InRoom(const ViewSetup &own, float aspect) const
{
   const float room = m_roomBottom - m_roomTop;
   const auto high = [&](const ViewSetup &v)
   {
      ModelViewProj mvp(1);
      v.ComputeMVP(m_player->m_ptable, aspect, false, mvp);
      float top, bottom;
      return Reach(mvp.GetModelViewProj(0), top, bottom) ? bottom - top : 0.f;
   };
   const bool usual = own.mMode == VLM_LEGACY && fmodf(own.mViewportRotation, 360.f) == 0.f;
   const float before = high(own);
   if (usual && fabsf(before - room) < 0.02f)
      return own;
   ViewSetup v;
   v.mMode = VLM_LEGACY;
   v.mFOV = usual ? own.mFOV : 50.f; // the app's own view for phones
   v.mLayback = usual ? own.mLayback : 40.f;
   v.mSceneScaleZ = usual ? own.mSceneScaleZ : 1.f;
   v.mViewX = v.mViewY = v.mViewZ = 0.f;
   float steep = 0.f, flat = 80.f;
   for (int i = 0; i < 14; i++)
   {
      v.mLookAt = 0.5f * (steep + flat);
      (high(v) > room ? steep : flat) = v.mLookAt;
   }
   PLOGI << "Versus: room " << m_roomTop << " to " << m_roomBottom << ", the table was " << before << " high at " << own.mLookAt << " degrees and is " << high(v) << " at " << v.mLookAt;
   return v;
}

// A script may let them go again, as some do while they set the table up
void VersusLink::HoldFlippers()
{
   for (HitFlipper *const f : m_raised)
      f->m_flipperMover.SetSolenoidState(true);
}

void VersusLink::RaiseFlippers(bool up)
{
   if (!up)
   {
      for (HitFlipper *const f : m_raised)
         f->m_flipperMover.SetSolenoidState(false);
      m_raised.clear();
      return;
   }
   for (HitFlipper *const f : m_player->m_physics->GetFlippers())
      if (!f->m_flipperMover.m_solState && f->m_flipperMover.m_flipperradius >= 40.f)
      {
         f->m_flipperMover.SetSolenoidState(true);
         m_raised.push_back(f);
      }
}

// Where the table begins and ends, shares of the height, the first line on top
bool VersusLink::Reach(const Matrix3D &m, float &top, float &bottom) const
{
   top = FLT_MAX;
   bottom = -FLT_MAX;
   for (int i = 0; i < 8; i++)
   {
      const float x = m_left + ((i & 1) ? m_width : 0.f), y = m_top + ((i & 2) ? m_height : 0.f), z = (i & 4) ? BOX_Z : 0.f;
      const float w = m._14 * x + m._24 * y + m._34 * z + m._44;
      if (w <= 1e-6f)
         return false;
      const float at = 0.5f - 0.5f * (m._12 * x + m._22 * y + m._32 * z + m._42) / w;
      top = std::min(top, at);
      bottom = std::max(bottom, at);
   }
   return true;
}

float VersusLink::MoveDown(const Matrix3D &m) const
{
   float top, bottom;
   return m_inRoom && Reach(m, top, bottom) ? std::min(m_roomTop - top, m_roomBottom - bottom) : 0.f;
}

bool VersusLink::IsCapture(const char *name) { return name && strncmp(name, "__versus_", 9) == 0; }

// Cuts the table out of the frame, small, and keeps how to find a place of the table in it.
void VersusLink::DeliverCapture(const char *name, const uint8_t *bgra, uint32_t width, uint32_t height, uint32_t pitch, bool yflip, bool swapRB, bool glDepth)
{
   std::lock_guard<std::mutex> life(s_life);
   VersusLink *const link = g_versus;
   if (!link || link->m_frame.load(std::memory_order_acquire) != ASKED || strcmp(name, link->m_frameName) != 0)
      return;
   const auto pixel = [&](int x, int y) { return bgra + (size_t)(yflip ? (int)height - 1 - y : y) * pitch + (size_t)x * 4; };
   // clip space from a place on the table: x * row 0 + y * row 1 + z * row 2 + row 3
   const Matrix3D &m = link->m_frameCamera;
   const float at[4][4] = { { m._11, m._12, m._13, m._14 }, { m._21, m._22, m._23, m._24 }, { m._31, m._32, m._33, m._34 }, { m._41, m._42, m._43, m._44 } };
   float px[4], py[4], pw[4]; // pixels of the frame times w, for x, y, z and 1
   for (int i = 0; i < 4; i++)
   {
      pw[i] = at[i][3];
      px[i] = (at[i][0] + pw[i]) * 0.5f * (float)width;
      py[i] = (pw[i] - at[i][1]) * 0.5f * (float)height;
   }
   // from the corner of the table
   for (float *const p : { px, py, pw })
      p[3] += p[0] * link->m_left + p[1] * link->m_top;

   float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
   bool seen = true;
   for (int i = 0; i < 8; i++)
   {
      const float x = (i & 1) ? link->m_width : 0.f, y = (i & 2) ? link->m_height : 0.f, z = (i & 4) ? BOX_Z : 0.f;
      const auto on = [&](const float *p) { return p[0] * x + p[1] * y + p[2] * z + p[3]; };
      const float w = on(pw);
      if (w <= 1e-6f)
      {
         seen = false;
         break;
      }
      l = std::min(l, on(px) / w);
      r = std::max(r, on(px) / w);
      t = std::min(t, on(py) / w);
      b = std::max(b, on(py) / w);
   }
   const int x0 = std::clamp((int)l, 0, (int)width), x1 = std::clamp((int)r + 1, 0, (int)width);
   const int y0 = std::clamp((int)t, 0, (int)height), y1 = std::clamp((int)b + 1, 0, (int)height);
   const int step = std::max(1, (int)lroundf((float)(y1 - y0) / 900.f));
   const int w = (x1 - x0) / step, h = (y1 - y0) / step;
   if (!seen || w < 32 || h < 32)
   {
      PLOGE << "Versus: the table is not in the picture: " << l << ' ' << t << ' ' << r << ' ' << b << " of " << width << " x " << height;
      link->m_frame.store(FAILED, std::memory_order_release);
      return;
   }
   if (link->m_frameName == CAPTURE_DEPTH)
   {
      // depth in clip space is a * w + b for every place on the table, so what the buffer holds gives w back
      float zw = 0.f, ww = 0.f;
      for (int i = 0; i < 3; i++)
      {
         zw += at[i][2] * at[i][3];
         ww += at[i][3] * at[i][3];
      }
      const float a = zw / std::max(ww, 1e-20f), off = at[3][2] - a * at[3][3];
      std::vector<float> far((size_t)w * h, 0.f);
      float lo = FLT_MAX, hi = -FLT_MAX;
      for (int y = 0; y < h; y++)
         for (int x = 0; x < w; x++)
         {
            const uint8_t *const p = pixel(x0 + x * step + step / 2, y0 + y * step + step / 2);
            const double depth = p[swapRB ? 0 : 2] / 255.0 + p[1] / 65025.0 + p[swapRB ? 2 : 0] / 16581375.0;
            const double z = (glDepth ? depth * 2.0 - 1.0 : depth) - a;
            if (depth > 0.99999 || depth <= 0.0 || fabs(z) < 1e-9)
               continue;
            const float d = (float)(off / z);
            if (d <= 0.f)
               continue;
            far[(size_t)y * w + x] = d;
            lo = std::min(lo, d);
            hi = std::max(hi, d);
         }
      if (hi <= lo)
      {
         PLOGE << "Versus: the distances are all the same";
         link->m_frame.store(FAILED, std::memory_order_release);
         return;
      }
      link->m_frameNear = lo;
      link->m_frameStep = (hi - lo) / 65534.f;
      link->m_frameDepth.resize(far.size());
      for (size_t i = 0; i < far.size(); i++)
         link->m_frameDepth[i] = far[i] > 0.f ? (uint16_t)(1 + std::clamp((int)lroundf((far[i] - lo) / link->m_frameStep), 0, 65534)) : 0;
   }
   else
   {
      link->m_framePixels.resize((size_t)w * h);
      for (int y = 0; y < h; y++)
         for (int x = 0; x < w; x++)
         {
            uint32_t c[3] = { 0, 0, 0 };
            for (int j = 0; j < step; j++)
            {
               const uint8_t *p = pixel(x0 + x * step, y0 + y * step + j);
               for (int i = 0; i < step; i++, p += 4)
                  for (int k = 0; k < 3; k++)
                     c[k] += p[k];
            }
            const uint32_t n = (uint32_t)(step * step);
            const uint32_t blue = c[swapRB ? 2 : 0] / n, green = c[1] / n, red = c[swapRB ? 0 : 2] / n;
            link->m_framePixels[(size_t)y * w + x] = 0xFF000000u | (red << 16) | (green << 8) | blue;
         }
   }
   link->m_frameBall.clear();
   if (link->m_frameName == CAPTURE_BALL)
   {
      const float p[3] = { link->m_pose.x - link->m_left, link->m_pose.y - link->m_top, link->m_pose.z };
      float bl, bt, br, bb;
      if (Span(px, pw, p, link->m_poseRadius, bl, br) && Span(py, pw, p, link->m_poseRadius, bt, bb))
      {
         if (link->m_player->m_renderer->m_ballAntiStretch)
         {
            const float half = 0.25f * ((br - bl) + (bb - bt)), mx = 0.5f * (bl + br), my = 0.5f * (bt + bb);
            bl = mx - half;
            br = mx + half;
            bt = my - half;
            bb = my + half;
         }
         const int side = std::clamp((int)ceilf(std::max(br - bl, bb - bt)), 8, MAX_BALL);
         link->m_frameBall.resize((size_t)side * side);
         for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++)
            {
               const float fx = std::clamp(bl + (br - bl) * ((float)x + 0.5f) / (float)side - 0.5f, 0.f, (float)width - 2.f);
               const float fy = std::clamp(bt + (bb - bt) * ((float)y + 0.5f) / (float)side - 0.5f, 0.f, (float)height - 2.f);
               const int ix = (int)fx, iy = (int)fy;
               const float kx = fx - (float)ix, ky = fy - (float)iy;
               const uint8_t *const q[4] = { pixel(ix, iy), pixel(ix + 1, iy), pixel(ix, iy + 1), pixel(ix + 1, iy + 1) };
               uint32_t c[3];
               for (int i = 0; i < 3; i++)
                  c[i] = (uint32_t)(((float)q[0][i] * (1.f - kx) + (float)q[1][i] * kx) * (1.f - ky) + ((float)q[2][i] * (1.f - kx) + (float)q[3][i] * kx) * ky + 0.5f);
               link->m_frameBall[(size_t)y * side + x] = 0xFF000000u | (c[swapRB ? 0 : 2] << 16) | (c[1] << 8) | c[swapRB ? 2 : 0];
            }
      }
   }
   link->m_frameW = w;
   link->m_frameH = h;
   for (int i = 0; i < 4; i++)
   {
      link->m_frameView[i] = (px[i] - (float)x0 * pw[i]) / (float)(w * step);
      link->m_frameView[4 + i] = (py[i] - (float)y0 * pw[i]) / (float)(h * step);
      link->m_frameView[8 + i] = pw[i];
   }
   link->m_frame.store(ARRIVED, std::memory_order_release);
}

// Without a photo: the table's playfield image, small and flat. Not every table has one; the app then draws the walls.
void VersusLink::BuildPicture()
{
   const PinTable *const table = m_player->m_ptable;
   const Texture *const image = table->GetImage(table->m_image);
   if (!image || image->GetFileSize() == 0 || image->IsHDR())
      return;
   const std::shared_ptr<const BaseTexture> raw = image->GetRawBitmap(false, PICTURE_HEIGHT);
   if (!raw)
      return;
   // B, G, R, A in memory: 0xAARRGGBB as a number, what Android's Bitmap takes
   const std::shared_ptr<const BaseTexture> bgra = raw->ToBGRA();
   if (!bgra || bgra->width() < 16 || bgra->height() < 16)
      return;
   m_pictureW = (int)bgra->width();
   m_pictureH = (int)bgra->height();
   m_picture.resize((size_t)m_pictureW * m_pictureH);
   for (int y = 0; y < m_pictureH; y++)
      memcpy(&m_picture[(size_t)y * m_pictureW], static_cast<const uint8_t *>(bgra->datac()) + (size_t)y * bgra->pitch(), (size_t)m_pictureW * 4);
   // where the playfield has a hole ToBGRA() draws a checkerboard, for a list of images: here it is just dark
   for (uint32_t &p : m_picture)
      p = (p >> 24) == 0 ? 0xFF0E1420u : (p | 0xFF000000u);
}

std::string VersusLink::Layout()
{
   std::lock_guard<std::mutex> life(s_life);
   if (!g_versus)
      return {};
   std::lock_guard<std::mutex> lock(g_versus->m_mutex);
   return g_versus->m_layout;
}

std::vector<uint8_t> VersusLink::State()
{
   std::lock_guard<std::mutex> life(s_life);
   if (!g_versus)
      return {};
   std::lock_guard<std::mutex> lock(g_versus->m_mutex);
   return g_versus->m_snapshot;
}

std::vector<uint32_t> VersusLink::Picture()
{
   std::lock_guard<std::mutex> life(s_life);
   if (!g_versus)
      return {};
   const VersusLink &link = *g_versus;
   std::lock_guard<std::mutex> lock(g_versus->m_mutex);
   if (!link.m_pictureDone)
      return {};
   const bool depth = !link.m_pictureDepth.empty();
   std::vector<uint32_t> all(PICTURE_HEAD, 0u);
   all[0] = (uint32_t)link.m_pictureW;
   all[1] = (uint32_t)link.m_pictureH;
   memcpy(&all[2], link.m_view, sizeof(link.m_view));
   if (depth)
   {
      all[14] = 1;
      memcpy(&all[15], &link.m_depthNear, sizeof(float));
      memcpy(&all[16], &link.m_depthStep, sizeof(float));
   }
   all[17] = (uint32_t)lround(sqrt((double)link.m_pictureBall.size()));
   all[18] = link.m_pictureRound ? 1u : 0u;
   all[19] = (uint32_t)link.m_pictureMore;
   all.insert(all.end(), link.m_picture.begin(), link.m_picture.end());
   for (size_t i = 0; i < link.m_pictureDepth.size(); i += 2)
      all.push_back(link.m_pictureDepth[i] | (i + 1 < link.m_pictureDepth.size() ? (uint32_t)link.m_pictureDepth[i + 1] << 16 : 0u));
   all.insert(all.end(), link.m_pictureBall.begin(), link.m_pictureBall.end());
   return all;
}

void VersusLink::SetRoom(float top, float bottom)
{
   s_roomTop.store(top);
   s_roomBottom.store(bottom);
}

void VersusLink::SetEffects(uint32_t effects)
{
   std::lock_guard<std::mutex> life(s_life);
   s_effects.store(effects); // the app says HOLD while the table still loads
   if (g_versus)
      g_versus->m_effects.store(effects);
}
