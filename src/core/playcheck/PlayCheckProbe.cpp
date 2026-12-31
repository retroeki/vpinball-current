// license:GPLv3+

#include "core/stdafx.h"

#include "PlayCheckProbe.h"

#include "plugins/MsgPluginManager.h"
#include "core/VPXPluginAPIImpl.h"
#include "core/versus/VersusLink.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
std::mutex g_configMutex;
std::vector<int> g_addresses;
std::string g_scoreName = "Score";
// set when the app names the score variable: a table without a ROM, even if a script made a PinMAME controller
bool g_scriptOnly = false;

// Must match the PinMAME plugin's PinMAMENvramQuery and the host's VPinballNvramQuery.
struct NvramQuery
{
   uint8_t* buffer;
   int maxBytes;
   int bytesWritten;
   int isNvramTable;
};

// Must match the PinMAME plugin's PinMAMESwitchChanged.
struct SwitchChanged
{
   int switchNum;
   int state;
};

constexpr int kMaxNvram = 131118; // CORE_MAXNVRAM (wpc/core.h)
constexpr int kSwitchSlots = 4096;
const char* const kHex = "0123456789ABCDEF";

bool SameName(const OLECHAR* a, const std::string& b)
{
   if (!a)
      return false;
   size_t i = 0;
   for (; a[i] && i < b.size(); i++)
   {
      const int x = (a[i] >= 'A' && a[i] <= 'Z') ? a[i] + 32 : a[i];
      const int y = (b[i] >= 'A' && b[i] <= 'Z') ? b[i] + 32 : (unsigned char)b[i];
      if (x != y)
         return false;
   }
   return !a[i] && i == b.size();
}

// Where tables without a ROM keep their scores, most common first (1,334 table scripts: 439 of 448 use Score).
const char* const kScoreNames[] = { "Score", "PlayerScore", "Scores", "P1Score", "TheScore" };

bool SameText(const char* a, const std::string& b)
{
   const size_t n = strlen(a);
   if (n != b.size())
      return false;
   for (size_t i = 0; i < n; i++)
      if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
         return false;
   return true;
}

// Only a variable is read, never a function: calling a function could change the game.
// The index in names of the first one the script defines, or -1.
int FindScriptVariable(IDispatch* disp, const std::vector<std::string>& names)
{
   CComPtr<ITypeInfo> ti;
   if (FAILED(disp->GetTypeInfo(0, LOCALE_USER_DEFAULT, &ti)) || !ti)
      return -1;
   TYPEATTR* ta = nullptr;
   if (FAILED(ti->GetTypeAttr(&ta)) || !ta)
      return -1;
   int found = -1;
   for (UINT i = 0; i < ta->cVars && found != 0; i++)
   {
      VARDESC* vd = nullptr;
      if (FAILED(ti->GetVarDesc(i, &vd)) || !vd)
         continue;
      BSTR n = nullptr;
      UINT got = 0;
      if (SUCCEEDED(ti->GetNames(vd->memid, &n, 1, &got)) && got == 1)
      {
         for (int k = 0; k < (int)names.size() && (found < 0 || k < found); k++)
            if (SameName(n, names[k]))
               found = k;
         SysFreeString(n);
      }
      ti->ReleaseVarDesc(vd);
   }
   ti->ReleaseTypeAttr(ta);
   return found;
}

void AppendNumber(const VARIANT& v, std::string& out)
{
   out += ',';
   VARIANT d;
   VariantInit(&d);
   if (SUCCEEDED(VariantChangeType(&d, const_cast<VARIANT*>(&v), 0, VT_R8)))
   {
      const double x = V_R8(&d);
      char b[48];
      if (std::isfinite(x) && x == std::floor(x) && std::fabs(x) < 1e15)
         snprintf(b, sizeof(b), "%.0f", x);
      else
         snprintf(b, sizeof(b), "%.7g", x);
      out += b;
   }
   VariantClear(&d);
}

// ",a,b,c,d,e" from an array (its first five), ",a" from a number, as the desktop recorder wrote them
void AppendNumbers(VARIANT& v, std::string& out)
{
   VARIANT* pv = &v;
   if (V_VT(pv) == (VT_BYREF | VT_VARIANT) && V_VARIANTREF(pv))
      pv = V_VARIANTREF(pv);
   if (V_VT(pv) & VT_ARRAY)
   {
      SAFEARRAY* psa = (V_VT(pv) & VT_BYREF) ? (V_ARRAYREF(pv) ? *V_ARRAYREF(pv) : nullptr) : V_ARRAY(pv);
      if (!psa || SafeArrayGetDim(psa) != 1)
         return;
      VARTYPE vt = VT_EMPTY;
      LONG lb = 0, ub = -1;
      if (FAILED(SafeArrayGetVartype(psa, &vt)) || vt != VT_VARIANT || FAILED(SafeArrayGetLBound(psa, 1, &lb)) || FAILED(SafeArrayGetUBound(psa, 1, &ub)))
         return;
      for (LONG i = lb; i <= ub && i < lb + 5; i++)
      {
         VARIANT el;
         VariantInit(&el);
         if (SUCCEEDED(SafeArrayGetElement(psa, &i, &el)))
            AppendNumber(el, out);
         else
            out += ',';
         VariantClear(&el);
      }
      return;
   }
   switch (V_VT(pv))
   {
   case VT_I1: case VT_I2: case VT_I4: case VT_I8: case VT_UI1: case VT_UI2: case VT_UI4: case VT_UI8: case VT_INT: case VT_UINT: case VT_R4: case VT_R8: case VT_CY: case VT_DECIMAL:
      AppendNumber(*pv, out);
      break;
   default: break;
   }
}
}

void PlayCheckProbe::Configure(const std::vector<int>& addresses, const std::string& scoreName)
{
   std::lock_guard<std::mutex> lock(g_configMutex);
   g_addresses = addresses;
   g_scoreName = scoreName.empty() ? "Score" : scoreName;
   g_scriptOnly = !scoreName.empty();
}

PlayCheckProbe::~PlayCheckProbe()
{
   if (m_nvramMsgId)
   {
      MsgPI::MsgPluginManager::GetInstance().GetMsgAPI().ReleaseMsgID(m_nvramMsgId);
      m_nvramMsgId = 0;
   }
   if (m_switchMsgId)
   {
      auto& msgApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
      msgApi.UnsubscribeMsg(m_switchMsgId, &OnSwitchMsg);
      msgApi.ReleaseMsgID(m_switchMsgId);
      m_switchMsgId = 0;
   }
}

void PlayCheckProbe::Begin()
{
   m_begun = true;
   {
      std::lock_guard<std::mutex> lock(g_configMutex);
      m_addresses = g_addresses;
      m_scoreName = g_scoreName;
      m_scriptOnly = g_scriptOnly;
   }
   m_balls.reserve(16);
   m_switches.reserve(64);
   m_switchState.assign(kSwitchSlots, 0);

   // the flippers the recorder measures against: by name, else the two lowest
   vector<Flipper*> all;
   for (IEditable* e : g_pplayer->m_ptable->m_vedit)
   {
      if (!e || e->GetItemType() != ItemTypeEnum::eItemFlipper)
         continue;
      Flipper* f = (Flipper*)e;
      all.push_back(f);
      string n = e->GetName();
      std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)std::tolower(c); });
      if (n == "leftflipper")
         m_left = f;
      else if (n == "rightflipper")
         m_right = f;
   }
   if (!m_left || !m_right)
   {
      std::sort(all.begin(), all.end(), [](Flipper* a, Flipper* b) { return a->m_d.m_Center.y > b->m_d.m_Center.y; });
      if (all.size() >= 2)
      {
         const bool firstIsLeft = all[0]->m_d.m_Center.x < all[1]->m_d.m_Center.x;
         if (!m_left)
            m_left = firstIsLeft ? all[0] : all[1];
         if (!m_right)
            m_right = firstIsLeft ? all[1] : all[0];
      }
      else if (all.size() == 1 && !m_left && !m_right)
         m_left = all[0];
   }

   m_rec.SetScoreAddresses(m_addresses);

   auto& msgApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   // message ids are taken here, on the game thread; the app's thread only broadcasts with them
   m_nvramMsgId = msgApi.GetMsgID("VPINBALL", "GET_NVRAM");
   m_switchMsgId = msgApi.GetMsgID("VPINBALL", "SWITCH_CHANGED");
   msgApi.SubscribeMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), m_switchMsgId, &OnSwitchMsg, this);
}

void PlayCheckProbe::OnPhysicsCycle()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return;
   if (!m_begun)
      Begin();
   if (m_switchPending.load(std::memory_order_acquire))
      DrainSwitches();
   const uint32_t now = g_pplayer->m_time_msec;
   if (now < m_nextMs)
      return;
   m_nextMs = now - now % 10 + 10;
   PcTick t;
   FillTick(t);
   m_rec.Tick(t, &TailThunk, this);
}

void PlayCheckProbe::TakeBalls()
{
   m_balls.clear();
   for (const HitBall* hb : g_pplayer->m_vball)
   {
      if (!hb)
         continue;
      PcBall b;
      int id = 0; // the id the script sees, as the desktop recorder read it
      if (hb->m_pBall)
         hb->m_pBall->get_ID(&id);
      b.id = (unsigned)id;
      b.x = hb->m_d.m_pos.x;
      b.y = hb->m_d.m_pos.y;
      b.vx = hb->m_d.m_vel.x;
      b.vy = hb->m_d.m_vel.y;
      b.vz = hb->m_d.m_vel.z;
      b.radius = hb->m_d.m_radius;
      b.mass = hb->m_d.m_mass;
      m_balls.push_back(b);
   }
}

void PlayCheckProbe::FillTick(PcTick& t)
{
   PinTable* const tb = g_pplayer->m_ptable;
   t.ms = g_pplayer->m_time_msec;
   t.realUs = usec();
   TakeBalls();
   t.balls = m_balls.data();
   t.nBalls = (int)m_balls.size();
   const auto flipper = [](Flipper* f, PcFlipper& o) {
      if (!f)
         return;
      o.present = true;
      o.x = f->m_d.m_Center.x;
      o.y = f->m_d.m_Center.y;
      o.length = f->m_d.m_FlipperRadiusMax;
      o.startAngleDeg = f->m_d.m_StartAngle;
      float v = 0.f;
      f->get_CurrentAngle(&v);
      o.angleDeg = v;
      v = 0.f;
      f->get_Strength(&v);
      o.strength = v;
   };
   flipper(m_left, t.left);
   flipper(m_right, t.right);
   t.bottom = tb->m_bottom;
   t.gravity = tb->GetGravity();
   t.slopeMin = tb->m_angletiltMin;
   t.slopeMax = tb->m_angletiltMax;
   t.difficulty = tb->GetGlobalDifficulty();
}

int PlayCheckProbe::FetchNvram(int& isRomTable)
{
   // the caller holds m_nvMutex
   isRomTable = 0;
   if (!m_nvramMsgId)
      return 0;
   if (m_nv.empty())
      m_nv.resize(kMaxNvram);
   NvramQuery q { m_nv.data(), (int)m_nv.size(), 0, 0 };
   MsgPI::MsgPluginManager::GetInstance().GetMsgAPI().BroadcastMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), m_nvramMsgId, &q);
   isRomTable = q.isNvramTable;
   return q.bytesWritten;
}

void PlayCheckProbe::Snapshot(const char* tag)
{
   if (m_scriptOnly)
      return;
   std::lock_guard<std::mutex> lock(m_nvMutex);
   int isRom = 0;
   const int n = FetchNvram(isRom);
   if (n <= 0)
      return;
   const uint32_t ms = g_pplayer ? g_pplayer->m_time_msec : 0;
   if (!m_loadTaken)
   {
      m_loadTaken = true;
      m_rec.Memory(ms, "load", m_nv.data(), n);
   }
   if (strcmp(tag, "load") != 0)
      m_rec.Memory(ms, tag, m_nv.data(), n);
}

void PlayCheckProbe::Tail(std::string& out)
{
   ReadScores(out);
   // A match can count a game that has no map of its memory, when the plugin knows its scores: written as a script's are
   if (out.empty() && VersusLink::IsOn())
   {
      const VersusLink::GameScores game = VersusLink::ReadGameScores();
      for (int i = 0; i < game.count && i < 4; i++)
         out += ',' + std::to_string(game.scores[i]);
   }
}

void PlayCheckProbe::ReadScores(std::string& out)
{
   if (m_scriptOnly)
   {
      // core.vbs can create a PinMAME controller that never runs a ROM; the script holds the scores
      ReadScriptScores(out);
      return;
   }
   int isRom = 0;
   {
      std::lock_guard<std::mutex> lock(m_nvMutex);
      const int n = FetchNvram(isRom);
      if (n > 0)
      {
         if (!m_loadTaken)
         {
            m_loadTaken = true;
            m_rec.Memory(g_pplayer->m_time_msec, "load", m_nv.data(), n);
         }
         for (const int a : m_addresses)
         {
            const uint8_t v = (a >= 0 && a < n) ? m_nv[a] : 0;
            out += kHex[v >> 4];
            out += kHex[v & 15];
         }
         return;
      }
   }
   if (!isRom)
      ReadScriptScores(out);
}

void PlayCheckProbe::ReadScriptScores(std::string& out)
{
   if (m_scoreState < 0)
      return;
   CodeViewer* const cv = g_pplayer->m_ptable->m_pcv;
   if (!cv || !cv->m_pScript)
      return;
   CComPtr<IDispatch> disp;
   if (FAILED(cv->m_pScript->GetScriptDispatch(nullptr, &disp)) || !disp)
      return;
   if (m_scoreState == 0)
   {
      // the app's name first, then the usual ones
      std::vector<std::string> names { m_scoreName };
      for (const char* n : kScoreNames)
         if (!SameText(n, m_scoreName))
            names.emplace_back(n);
      const int k = FindScriptVariable(disp, names);
      if (k >= 0 && names[k].size() < 64)
      {
         OLECHAR name[64];
         size_t i = 0;
         for (; i < names[k].size(); i++)
            name[i] = (OLECHAR)(unsigned char)names[k][i];
         name[i] = 0;
         LPOLESTR names0 = name;
         DISPID id = 0;
         if (SUCCEEDED(disp->GetIDsOfNames(IID_NULL, &names0, 1, LOCALE_USER_DEFAULT, &id)))
         {
            m_scoreDispId = id;
            m_scoreState = 1;
            m_rec.Mark(g_pplayer->m_time_msec, "score:" + names[k]);
         }
      }
      // the script may still be setting up its variables; give up after five seconds
      if (m_scoreState == 0 && ++m_scoreTries >= 5)
         m_scoreState = -1;
      if (m_scoreState != 1)
         return;
   }
   DISPPARAMS none = { nullptr, nullptr, 0, 0 };
   VARIANT v;
   VariantInit(&v);
   if (SUCCEEDED(disp->Invoke((DISPID)m_scoreDispId, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &none, &v, nullptr, nullptr)))
      AppendNumbers(v, out);
   VariantClear(&v);
}

void PlayCheckProbe::OnSwitchMsg(const unsigned int, void* context, void* msgData)
{
   PlayCheckProbe* const self = static_cast<PlayCheckProbe*>(context);
   const SwitchChanged* const e = static_cast<const SwitchChanged*>(msgData);
   if (!self || !e)
      return;
   std::lock_guard<std::mutex> lock(self->m_switchMutex);
   // only a switch that was open and now closes counts
   const int sw = e->switchNum;
   if (sw >= 0 && sw < (int)self->m_switchState.size())
   {
      const uint8_t was = self->m_switchState[sw];
      self->m_switchState[sw] = e->state ? 1 : 0;
      if (!e->state || was)
         return;
   }
   else if (!e->state)
      return;
   if (self->m_switches.size() < 4096)
      self->m_switches.push_back(sw);
   self->m_switchPending.store(true, std::memory_order_release);
}

void PlayCheckProbe::DrainSwitches()
{
   {
      std::lock_guard<std::mutex> lock(m_switchMutex);
      m_drain.swap(m_switches);
      m_switchPending.store(false, std::memory_order_release);
   }
   if (!m_drain.empty() && m_rec.Started())
   {
      TakeBalls();
      for (const int sw : m_drain)
         m_rec.SwitchClosed(g_pplayer->m_time_msec, sw, m_balls.data(), (int)m_balls.size());
   }
   m_drain.clear();
}

const char* PlayCheckProbe::NameOf(int code) const
{
   if (code & 0x10000)
   {
      const unsigned int id = (unsigned int)code & 0xFFFF;
      for (const auto& a : g_pplayer->m_pininput.GetInputActions())
      {
         if (!a || a->GetActionId() != id)
            continue;
         const string& s = a->GetSettingId();
         if (s == "LeftFlipper") return "left";
         if (s == "RightFlipper") return "right";
         if (s == "LeftStagedFlipper" || s == "RightStagedFlipper") return "upper";
         if (s == "Start") return "start";
         if (s == "LaunchBall") return "plunger";
         if (s.rfind("Credit", 0) == 0) return "coin";
         if (s == "LeftNudge" || s == "RightNudge" || s == "CenterNudge") return "nudge";
         if (s == "ExtraBall" || s == "BuyIn") return "buyin";
         if (s == "Lockbar") return "launch";
         if (s == "SlamTilt") return "slam";
         if (s == "CoinDoor") return "door";
         if (s == "LeftMagna" || s == "RightMagna") return "magna";
         if (s == "Tilt") return "tilt";
         if (s == "Reset") return "reset";
         return "ui";
      }
      return "other";
   }
   // keyboard keys the script also receives as they are (the desktop recorder's names)
   switch (code)
   {
   case 3: return "buyin";
   case 4: case 5: case 6: return "coin";
   case 7: case 8: case 9: case 10: case 11: return "service";
   case 207: return "door";
   case 30: case 40: return "upper";
   case 199: return "slam";
   default: return "raw";
   }
}

void PlayCheckProbe::OnKey(int code, bool down)
{
   if (!g_pplayer)
      return;
   const char* const name = NameOf(code);
   // the ROM's memory as the game starts, before the key itself
   if (down && strcmp(name, "start") == 0)
      Snapshot("start");
   m_rec.Key(g_pplayer->m_time_msec, code, name, down);
}

void PlayCheckProbe::OnKeyEvent(const DISPPARAMS* params, bool down)
{
   if (!params || params->cArgs < 1 || !params->rgvarg)
      return;
   VARIANT v;
   VariantInit(&v);
   if (SUCCEEDED(VariantChangeType(&v, const_cast<VARIANT*>(&params->rgvarg[0]), 0, VT_I4)))
      OnKey((int)V_I4(&v), down);
   VariantClear(&v);
}

std::string PlayCheckProbe::Log()
{
   if (g_pplayer)
      Snapshot("end");
   return m_rec.Copy();
}

bool PlayCheckProbe::Beat(uint32_t& ms, std::string& tail) const { return m_rec.LastRow(ms, tail); }
