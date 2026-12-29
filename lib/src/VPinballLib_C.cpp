// license:GPLv3+

#include <core/stdafx.h>

#define SDL_MAIN_USE_CALLBACKS
#include <SDL3/SDL_main.h>
#include <SDL3/SDL.h>

#include "../include/vpinball/VPinballLib_C.h"
#include "VPinballLib.h"
#include "plugins/MsgPluginManager.h"
#include "core/versus/VersusLink.h"

#include <dlfcn.h>  // VPinballGenerateNVRAM: dlopen libpinmame.so for headless NVRAM gen
#include <atomic>

SDL_AppResult SDL_AppInit(void **appstate, int argc, char **argv)
{
   return VPinballLib::VPinballLib::Instance().AppInit(argc, argv) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
   VPinballLib::VPinballLib::Instance().AppIterate();
   return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
   VPinballLib::VPinballLib::Instance().AppEvent(event);
   return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
}

#ifdef __APPLE__
// For an iOS host app that owns the app lifecycle (its own UIApplication delegate / SwiftUI App),
// rather than letting SDL's main() run the app. Call once on the main thread, after the app has
// launched: SDL then creates its own full-screen window (see VPinballLib::AppInit) and drives the
// callbacks above from a display link. Returns 0 on success.
extern "C" int VPinball_IOSStart()
{
   SDL_SetMainReady();
   return SDL_EnterAppMainCallbacks(0, nullptr, SDL_AppInit, SDL_AppIterate, SDL_AppEvent, SDL_AppQuit);
}
#endif

VPINBALLAPI const char* VPinballGetVersionStringFull()
{
   thread_local string version;
   version = VPinballLib::VPinballLib::Instance().GetVersionStringFull();
   return version.c_str();
}

VPINBALLAPI void VPinballInit(VPinballEventCallback callback)
{
   VPinballLib::VPinballLib::Instance().Init(callback);
}

VPINBALLAPI void VPinballInitHeadless(VPinballEventCallback callback)
{
   VPinballLib::VPinballLib::Instance().InitHeadless(callback);
}

VPINBALLAPI void VPinballUpdateEventCallback(VPinballEventCallback callback)
{
   VPinballLib::VPinballLib::Instance().UpdateEventCallback(callback);
}

VPINBALLAPI void VPinballShutdown()
{
   VPinballLib::VPinballLib::Instance().Shutdown();
}

VPINBALLAPI int VPinballIsInitialized()
{
   return VPinballLib::VPinballLib::Instance().IsInitialized() ? 1 : 0;
}

VPINBALLAPI void VPinballLog(VPINBALL_LOG_LEVEL level, const char* pMessage)
{
   if (pMessage != nullptr)
      VPinballLib::VPinballLib::Instance().Log(level, pMessage);
}

VPINBALLAPI void VPinballResetLog()
{
   VPinballLib::VPinballLib::Instance().ResetLog();
}

VPINBALLAPI int VPinballLoadValueInt(const char* pSectionName, const char* pKey, int defaultValue)
{
    if (pSectionName == nullptr || pKey == nullptr)
      return defaultValue;

   return VPinballLib::VPinballLib::Instance().LoadValueInt(pSectionName, pKey, defaultValue);
}

VPINBALLAPI void VPinballSaveValueInt(const char* pSectionName, const char* pKey, int value)
{
   if (pSectionName == nullptr || pKey == nullptr)
      return;

   VPinballLib::VPinballLib::Instance().SaveValueInt(pSectionName, pKey, value);
}

VPINBALLAPI float VPinballLoadValueFloat(const char* pSectionName, const char* pKey, float defaultValue)
{
   if (pSectionName == nullptr || pKey == nullptr)
      return defaultValue;

   return VPinballLib::VPinballLib::Instance().LoadValueFloat(pSectionName, pKey, defaultValue);
}

VPINBALLAPI void VPinballSaveValueFloat(const char* pSectionName, const char* pKey, float value)
{
   if (pSectionName == nullptr || pKey == nullptr)
      return;

   VPinballLib::VPinballLib::Instance().SaveValueFloat(pSectionName, pKey, value);
}

VPINBALLAPI const char* VPinballLoadValueString(const char* pSectionName, const char* pKey, const char* pDefaultValue)
{
   if (pSectionName == nullptr || pKey == nullptr)
      return pDefaultValue;

   thread_local string value;
   value = VPinballLib::VPinballLib::Instance().LoadValueString(pSectionName, pKey, pDefaultValue);
   return value.c_str();
}

VPINBALLAPI void VPinballSaveValueString(const char* pSectionName, const char* pKey, const char* pValue)
{
   if (pSectionName == nullptr || pKey == nullptr || pValue == nullptr)
      return;

   VPinballLib::VPinballLib::Instance().SaveValueString(pSectionName, pKey, pValue);
}

VPINBALLAPI int VPinballLoadValueBool(const char* pSectionName, const char* pKey, int defaultValue)
{
   if (pSectionName == nullptr || pKey == nullptr)
      return defaultValue;

   return VPinballLib::VPinballLib::Instance().LoadValueBool(pSectionName, pKey, defaultValue != 0) ? 1 : 0;
}

VPINBALLAPI void VPinballSaveValueBool(const char* pSectionName, const char* pKey, int value)
{
   if (pSectionName == nullptr || pKey == nullptr)
      return;

   VPinballLib::VPinballLib::Instance().SaveValueBool(pSectionName, pKey, value != 0);
}

VPINBALLAPI VPINBALL_STATUS VPinballResetIni()
{
   return VPinballLib::VPinballLib::Instance().ResetIni();
}

VPINBALLAPI VPINBALL_STATUS VPinballResetTableIni()
{
   return VPinballLib::VPinballLib::Instance().ResetTableIni();
}

VPINBALLAPI void VPinballUpdateWebServer()
{
   VPinballLib::VPinballLib::Instance().UpdateWebServer();
}

VPINBALLAPI void VPinballRefreshWebServer()
{
   VPinballLib::VPinballLib::Instance().RefreshWebServer();
}

VPINBALLAPI VPINBALL_STATUS VPinballLoadTable(const char* pPath)
{
   if (pPath == nullptr)
      return VPINBALL_STATUS_FAILURE;

   return VPinballLib::VPinballLib::Instance().LoadTable(pPath);
}

VPINBALLAPI void VPinballCancelLoading()
{
   VPinballLib::VPinballLib::Instance().CancelLoading();
}

VPINBALLAPI VPINBALL_STATUS VPinballExtractTableScript()
{
   return VPinballLib::VPinballLib::Instance().ExtractTableScript();
}

VPINBALLAPI VPINBALL_STATUS VPinballPlay()
{
   return VPinballLib::VPinballLib::Instance().Play();
}

VPINBALLAPI VPINBALL_STATUS VPinballStop()
{
   return VPinballLib::VPinballLib::Instance().Stop();
}

VPINBALLAPI VPINBALL_STATUS VPinballPause()
{
   return VPinballLib::VPinballLib::Instance().Pause();
}

VPINBALLAPI VPINBALL_STATUS VPinballResume()
{
   return VPinballLib::VPinballLib::Instance().Resume();
}

VPINBALLAPI VPINBALL_STATUS VPinballSoftPause()
{
   return VPinballLib::VPinballLib::Instance().SoftPause();
}

VPINBALLAPI VPINBALL_STATUS VPinballSoftResume()
{
   return VPinballLib::VPinballLib::Instance().SoftResume();
}

VPINBALLAPI VPINBALL_STATUS VPinballRefreshPlugins()
{
   return VPinballLib::VPinballLib::Instance().RefreshPlugins();
}

VPINBALLAPI VPINBALL_STATUS VPinballPushKeyEvent(int scancode, int pressed)
{
   return VPinballLib::VPinballLib::Instance().PushKeyEvent(scancode, pressed != 0);
}

VPINBALLAPI VPINBALL_STATUS VPinballSetReplayExportSurface(void* nativeWindow, int width, int height)
{
   return VPinballLib::VPinballLib::Instance().SetReplayExportSurface(nativeWindow, width, height);
}

VPINBALLAPI VPINBALL_STATUS VPinballSetReplayExportFrameCallback(VPinballReplayFrameCallback callback)
{
   return VPinballLib::VPinballLib::Instance().SetReplayExportFrameCallback(callback);
}

VPINBALLAPI VPINBALL_STATUS VPinballSetThermalStatus(int status)
{
   return VPinballLib::VPinballLib::Instance().SetThermalStatus(status);
}

VPINBALLAPI VPINBALL_STATUS VPinballSetBatteryTempC(float tempC)
{
   return VPinballLib::VPinballLib::Instance().SetBatteryTempC(tempC);
}

VPINBALLAPI VPINBALL_STATUS VPinballSetBloomStrength(float strength)
{
   return VPinballLib::VPinballLib::Instance().SetBloomStrength(strength);
}

VPINBALLAPI float VPinballGetBloomStrength()
{
   return VPinballLib::VPinballLib::Instance().GetBloomStrength();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetReflectionMode(int mode)
{
   return VPinballLib::VPinballLib::Instance().SetReflectionMode(mode);
}

VPINBALLAPI int VPinballGetReflectionMode()
{
   return VPinballLib::VPinballLib::Instance().GetReflectionMode();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGBrightness(float v)  { return VPinballLib::VPinballLib::Instance().SetUserCGBrightness(v); }
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGContrast(float v)    { return VPinballLib::VPinballLib::Instance().SetUserCGContrast(v); }
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGSaturation(float v)  { return VPinballLib::VPinballLib::Instance().SetUserCGSaturation(v); }
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGTemperature(float v) { return VPinballLib::VPinballLib::Instance().SetUserCGTemperature(v); }
VPINBALLAPI float VPinballGetUserCGBrightness()  { return VPinballLib::VPinballLib::Instance().GetUserCGBrightness(); }
VPINBALLAPI float VPinballGetUserCGContrast()    { return VPinballLib::VPinballLib::Instance().GetUserCGContrast(); }
VPINBALLAPI float VPinballGetUserCGSaturation()  { return VPinballLib::VPinballLib::Instance().GetUserCGSaturation(); }
VPINBALLAPI float VPinballGetUserCGTemperature() { return VPinballLib::VPinballLib::Instance().GetUserCGTemperature(); }

VPINBALLAPI VPINBALL_STATUS VPinballSetEmissionScale(float scale)
{
   return VPinballLib::VPinballLib::Instance().SetEmissionScale(scale);
}

VPINBALLAPI float VPinballGetEmissionScale()
{
   return VPinballLib::VPinballLib::Instance().GetEmissionScale();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetFOV(float fov)
{
   return VPinballLib::VPinballLib::Instance().SetFOV(fov);
}

VPINBALLAPI float VPinballGetFOV()
{
   return VPinballLib::VPinballLib::Instance().GetFOV();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetLookAt(float lookAt)
{
   return VPinballLib::VPinballLib::Instance().SetLookAt(lookAt);
}

VPINBALLAPI float VPinballGetLookAt()
{
   return VPinballLib::VPinballLib::Instance().GetLookAt();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetLayback(float layback)
{
   return VPinballLib::VPinballLib::Instance().SetLayback(layback);
}

VPINBALLAPI float VPinballGetLayback()
{
   return VPinballLib::VPinballLib::Instance().GetLayback();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetViewX(float x)
{
   return VPinballLib::VPinballLib::Instance().SetViewX(x);
}

VPINBALLAPI float VPinballGetViewX()
{
   return VPinballLib::VPinballLib::Instance().GetViewX();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetViewY(float y)
{
   return VPinballLib::VPinballLib::Instance().SetViewY(y);
}

VPINBALLAPI float VPinballGetViewY()
{
   return VPinballLib::VPinballLib::Instance().GetViewY();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetViewZ(float z)
{
   return VPinballLib::VPinballLib::Instance().SetViewZ(z);
}

VPINBALLAPI float VPinballGetViewZ()
{
   return VPinballLib::VPinballLib::Instance().GetViewZ();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetViewScaleX(float scaleX)
{
   return VPinballLib::VPinballLib::Instance().SetViewScaleX(scaleX);
}

VPINBALLAPI float VPinballGetViewScaleX()
{
   return VPinballLib::VPinballLib::Instance().GetViewScaleX();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetViewScaleY(float scaleY)
{
   return VPinballLib::VPinballLib::Instance().SetViewScaleY(scaleY);
}

VPINBALLAPI float VPinballGetViewScaleY()
{
   return VPinballLib::VPinballLib::Instance().GetViewScaleY();
}

VPINBALLAPI VPINBALL_STATUS VPinballCommitLiveTweaks()
{
   return VPinballLib::VPinballLib::Instance().CommitLiveTweaks();
}

VPINBALLAPI VPINBALL_VIEW_MODE VPinballGetViewMode()
{
   return VPinballLib::VPinballLib::Instance().GetViewMode();
}

VPINBALLAPI VPINBALL_STATUS VPinballSetViewMode(VPINBALL_VIEW_MODE mode)
{
   return VPinballLib::VPinballLib::Instance().SetViewMode(mode);
}

VPINBALLAPI VPINBALL_STATUS VPinballCycleViewMode()
{
   return VPinballLib::VPinballLib::Instance().CycleViewMode();
}

VPINBALLAPI VPINBALL_STATUS VPinballPlayerResized(int width, int height, int pixelWidth, int pixelHeight)
{
   return VPinballLib::VPinballLib::Instance().PlayerResized(width, height, pixelWidth, pixelHeight);
}

VPINBALLAPI VPINBALL_STATUS VPinballToggleScoreView(bool enable, int x, int y, int width, int height)
{
   return VPinballLib::VPinballLib::Instance().ToggleScoreView(enable, x, y, width, height);
}

VPINBALLAPI VPINBALL_STATUS VPinballGetScoreViewSourceSize(int* width, int* height)
{
   int w = 0, h = 0;
   VPINBALL_STATUS status = VPinballLib::VPinballLib::Instance().GetScoreViewSourceSize(w, h);
   if (width) *width = w;
   if (height) *height = h;
   return status;
}

VPINBALLAPI VPINBALL_STATUS VPinballGetScoreViewScoreSize(int* width, int* height)
{
   int w = 0, h = 0;
   VPINBALL_STATUS status = VPinballLib::VPinballLib::Instance().GetScoreViewScoreSize(w, h);
   if (width) *width = w;
   if (height) *height = h;
   return status;
}

VPINBALLAPI VPINBALL_STATUS VPinballCaptureScoreView()
{
   return VPinballLib::VPinballLib::Instance().CaptureScoreView();
}

VPINBALLAPI VPINBALL_STATUS VPinballGetScoreViewCapture(int* width, int* height, uint32_t* pixels, int maxPixels)
{
   int w = 0, h = 0;
   VPINBALL_STATUS status = VPinballLib::VPinballLib::Instance().GetScoreViewCapture(w, h, pixels, maxPixels);
   if (width) *width = w;
   if (height) *height = h;
   return status;
}

VPINBALLAPI VPINBALL_STATUS VPinballSetMusicVolume(int volume)
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   int clampedVolume = clamp(volume, 0, 100);
   return SDL_RunOnMainThread([](void* userdata) {
      int vol = *static_cast<int*>(userdata);
      if (g_pplayer) {
         g_pplayer->m_MusicVolume = vol;
         g_pplayer->UpdateVolume();
      }
   }, &clampedVolume, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALLAPI VPINBALL_STATUS VPinballSetSoundVolume(int volume)
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   int clampedVolume = clamp(volume, 0, 100);
   return SDL_RunOnMainThread([](void* userdata) {
      int vol = *static_cast<int*>(userdata);
      if (g_pplayer) {
         g_pplayer->m_SoundVolume = vol;
         g_pplayer->UpdateVolume();
      }
   }, &clampedVolume, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALLAPI int VPinballGetMusicVolume()
{
   if (!g_pplayer)
      return 100;
   return g_pplayer->m_MusicVolume;
}

VPINBALLAPI int VPinballGetSoundVolume()
{
   if (!g_pplayer)
      return 100;
   return g_pplayer->m_SoundVolume;
}

VPINBALLAPI VPINBALL_STATUS VPinballSetPinmameVolume(int volume)
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   int clampedVolume = clamp(volume, -32, 32);
   return SDL_RunOnMainThread([](void* userdata) {
      int vol = *static_cast<int*>(userdata);
      if (g_pplayer) {
         g_pplayer->m_PinmameVolume = vol;
         g_pplayer->UpdateVolume();
      }
   }, &clampedVolume, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALLAPI int VPinballGetPinmameVolume()
{
   if (!g_pplayer)
      return 0;
   return g_pplayer->m_PinmameVolume;
}

VPINBALLAPI const char* VPinballGetTableName()
{
   thread_local string tableName;
   tableName = VPinballLib::VPinballLib::Instance().GetTableName();
   return tableName.c_str();
}

VPINBALLAPI const char* VPinballGetTableVersion()
{
   thread_local string tableVersion;
   tableVersion = VPinballLib::VPinballLib::Instance().GetTableVersion();
   return tableVersion.c_str();
}

// Payload shape must match the PinMAME plugin's PinMAMENvramQuery struct.
namespace {
struct VPinballNvramQuery {
   uint8_t* buffer;
   int maxBytes;
   int bytesWritten;
   int isNvramTable;
};
}

VPINBALLAPI int VPinballGetNVRAM(uint8_t* buffer, int maxBytes, int* isNvramTable)
{
   if (isNvramTable) *isNvramTable = 0;
   if (!buffer || maxBytes <= 0) return 0;
   auto& msgApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   const unsigned int msgId = msgApi.GetMsgID("VPINBALL", "GET_NVRAM");
   VPinballNvramQuery q { buffer, maxBytes, 0, 0 };
   msgApi.BroadcastMsg(0, msgId, &q);
   msgApi.ReleaseMsgID(msgId);
   if (isNvramTable) *isNvramTable = q.isNvramTable;
   return q.bytesWritten;
}

VPINBALLAPI int VPinballGetPlayStats(uint32_t* wallMs, uint32_t* activeMs, uint32_t* ballsPlayed)
{
   if (wallMs) *wallMs = 0;
   if (activeMs) *activeMs = 0;
   if (ballsPlayed) *ballsPlayed = 0;
   if (!g_pplayer) return 0;
   if (wallMs) *wallMs = g_pplayer->m_playStats.GetWallMs();
   if (activeMs) *activeMs = g_pplayer->m_playStats.GetActiveMs();
   if (ballsPlayed) *ballsPlayed = g_pplayer->m_playStats.GetBallsDestroyed();
   return 1;
}

VPINBALLAPI int VPinballSetPlayCheck(const int* addresses, int count, const char* scoreName)
{
   std::vector<int> a;
   if (addresses && count > 0)
      a.assign(addresses, addresses + std::min(count, 4096));
   PlayCheckProbe::Configure(a, scoreName ? scoreName : "");
   return 1;
}

VPINBALLAPI char* VPinballCopyPlayCheckLog(int* length)
{
   if (length) *length = 0;
   if (!g_pplayer) return nullptr;
   const std::string log = g_pplayer->m_playCheck.Log();
   char* out = static_cast<char*>(malloc(log.size() + 1));
   if (!out) return nullptr;
   memcpy(out, log.data(), log.size());
   out[log.size()] = 0;
   if (length) *length = (int)log.size();
   return out;
}

VPINBALLAPI void VPinballFreePlayCheckLog(char* log) { free(log); }

VPINBALLAPI int VPinballGetPlayCheckBeat(uint32_t* ms, char* tail, int maxTail)
{
   if (ms) *ms = 0;
   if (tail && maxTail > 0) tail[0] = 0;
   if (!g_pplayer) return 0;
   uint32_t t = 0;
   std::string s;
   if (!g_pplayer->m_playCheck.Beat(t, s)) return 0;
   if (ms) *ms = t;
   if (tail && maxTail > 0)
   {
      const size_t n = std::min(s.size(), (size_t)maxTail - 1);
      memcpy(tail, s.data(), n);
      tail[n] = 0;
   }
   return 1;
}

VPINBALLAPI int VPinballSetVersus(int on)
{
   VersusLink::Configure(on != 0);
   return 1;
}

VPINBALLAPI char* VPinballCopyVersusLayout(int* length)
{
   const std::string s = VersusLink::Layout();
   if (length) *length = (int)s.size();
   if (s.empty()) return nullptr;
   char* out = static_cast<char*>(malloc(s.size()));
   if (out) memcpy(out, s.data(), s.size());
   return out;
}

VPINBALLAPI uint8_t* VPinballCopyVersusState(int* length)
{
   const std::vector<uint8_t> s = VersusLink::State();
   if (length) *length = (int)s.size();
   if (s.empty()) return nullptr;
   uint8_t* out = static_cast<uint8_t*>(malloc(s.size()));
   if (out) memcpy(out, s.data(), s.size());
   return out;
}

VPINBALLAPI uint32_t* VPinballCopyVersusPicture(int* length)
{
   const std::vector<uint32_t> p = VersusLink::Picture();
   if (length) *length = (int)p.size();
   if (p.empty()) return nullptr;
   uint32_t* out = static_cast<uint32_t*>(malloc(p.size() * 4));
   if (out) memcpy(out, p.data(), p.size() * 4);
   return out;
}

VPINBALLAPI void VPinballFreeVersus(void* p) { free(p); }

VPINBALLAPI int VPinballSetVersusEffects(uint32_t effects)
{
   VersusLink::SetEffects(effects);
   return 1;
}

VPINBALLAPI int VPinballSetVersusRoom(float top, float bottom)
{
   VersusLink::SetRoom(top, bottom);
   return 1;
}

VPINBALLAPI int VPinballGetVersusBall(void) { return VersusLink::BallNumber(); }

VPINBALLAPI int VPinballGetTournamentState(int* locked, int* underway, uint32_t* blockedCount, uint32_t* startPresses, uint32_t* creditPresses)
{
   if (locked) *locked = 0;
   if (underway) *underway = 0;
   if (blockedCount) *blockedCount = 0;
   if (startPresses) *startPresses = 0;
   if (creditPresses) *creditPresses = 0;
   if (!g_pplayer) return 0;
   if (locked) *locked = g_pplayer->m_pininput.IsTournamentLocked() ? 1 : 0;
   if (underway) *underway = g_pplayer->m_playStats.GetActiveMs() > 0 ? 1 : 0;
   if (blockedCount) *blockedCount = g_pplayer->m_pininput.GetTournamentBlockedCount();
   if (startPresses) *startPresses = g_pplayer->m_pininput.GetTournamentStartCount();
   if (creditPresses) *creditPresses = g_pplayer->m_pininput.GetTournamentCreditCount();
   return 1;
}

// ---------------------------------------------------------------------------
// Headless first-run NVRAM generation
//
// PinMAME (libpinmame.so) owns NVRAM: it loads <rom>.nv at the start of a run
// and writes it back when the emulation thread stops. We can therefore create a
// missing <rom>.nv WITHOUT the VPX player, renderer, SDL surface or B2S — by
// running the ROM headlessly here. libpinmame ships as its own .so reached only
// through the PinMAME plugin during play; we dlopen it so libvpinball's link
// graph is unchanged. The structs/enums below MIRROR libpinmame.h exactly and
// must stay in sync (ABI): see src/libpinmame/libpinmame.h.
// ---------------------------------------------------------------------------
namespace {

constexpr int PM_MAX_PATH = 512;          // PINMAME_MAX_PATH
constexpr int PM_CORE_MAXNVRAM = 131118;  // CORE_MAXNVRAM (wpc/core.h)

// Mirrors PinmameConfig. NOTE: vpmPath is an INLINE char[PINMAME_MAX_PATH], not a
// pointer, and all callbacks are pointer-sized — keep this layout exact.
struct PmConfig {
   int   audioFormat;        // PINMAME_AUDIO_FORMAT_INT16 = 0
   int   sampleRate;
   char  vpmPath[PM_MAX_PATH];
   void* cb_OnStateUpdated;
   void* cb_OnDisplayAvailable;
   void* cb_OnDisplayUpdated;
   void* cb_OnAudioAvailable;
   void* cb_OnAudioUpdated;
   void* cb_OnMechAvailable;
   void* cb_OnMechUpdated;
   void* cb_OnSolenoidUpdated;
   void* cb_OnConsoleDataUpdated;
   void* cb_IsKeyPressed;
   void* cb_OnLogMessage;
   void* cb_OnSoundCommand;
};

// Mirrors PinmameNVRAMState: { int nvramNo; uint8_t oldStat; uint8_t currStat; }
struct PmNvramState {
   int     nvramNo;
   uint8_t oldStat;
   uint8_t currStat;
};

typedef void (*pm_setconfig_t)(const PmConfig*);
typedef int  (*pm_run_t)(const char*);   // returns PINMAME_STATUS; OK == 0
typedef void (*pm_stop_t)();
typedef int  (*pm_isrunning_t)();
typedef int  (*pm_changednvram_t)(PmNvramState*);
typedef void (*pm_setint_t)(int);       // PinmameSetHandleKeyboard, PinmameSetHandleMechanics, PinmameSetSoundMode
typedef uint64_t (*pm_hwgen_t)();        // returns PINMAME_HARDWARE_GEN (enum : uint64_t); 0 when not running

constexpr uint64_t PM_GEN_WPC_ANY = 0xFF; // PINMAME_HARDWARE_GEN_WPCALPHA_1 .. PINMAME_HARDWARE_GEN_WPC95

// Forward libpinmame's internal logs to logcat during headless generation
// (otherwise a ROM-load failure / stall is invisible). Matches
// PinmameOnLogMessageCallback: (PINMAME_LOG_LEVEL, const char*, va_list, void*).
// Captures PinMAME's ROM-load result during a VPinballGenerateNVRAM boot so the
// caller can tell "ROM files missing/corrupt" apart from "ROM ran but has no
// NVRAM handler" — both otherwise look identical (emulator ran, no .nv produced).
// Reset at the top of VPinballGenerateNVRAM; written from the log callback below.
// The warm-up is sequential (one boot at a time, guarded by PinmameIsRunning and
// the launcher table lock), so plain statics are safe.
static bool g_romLoadFatal = false;
static std::string g_romLoadMissing;
// Set from another thread by VPinballSetGenerateNVRAMCancelled to end a boot early (iOS: CANCEL
// on the loading screen). Android never sets it: cancelling there kills the engine process.
static std::atomic<bool> g_genCancelled { false };

// libpinmame: Android loads libpinmame.so; on iOS it is linked into this library, so its
// functions are looked up in-process and there is nothing to close.
static void* OpenPinmame()
{
#if defined(__APPLE__)
   return RTLD_DEFAULT;
#else
   return dlopen("libpinmame.so", RTLD_NOW | RTLD_GLOBAL);
#endif
}

static void ClosePinmame(void* lib)
{
#if !defined(__APPLE__)
   dlclose(lib);
#endif
}

static void PmGenLog(int logLevel, const char* format, va_list args, void* /*userData*/)
{
   char buf[1024];
   vsnprintf(buf, sizeof(buf), format, args);
   // PinMAME's ROM-load summary prints "<file>  NOT FOUND" per missing file and
   // "required files are missing, the game cannot be run." when the romset is
   // unusable. Capture both: the fatal flag drives the caller's "corrupt ROM"
   // warning, the filename list is for diagnostics (logcat / JNI getter).
   if (strstr(buf, "required files are missing") || strstr(buf, "the game cannot be run"))
      g_romLoadFatal = true;
   if (strstr(buf, "NOT FOUND")) {
      const std::string s(buf);
      size_t start = 0;
      while (start < s.size()) {
         const size_t nl = s.find('\n', start);
         const std::string line = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
         if (line.find("NOT FOUND") != std::string::npos) {
            // The first whitespace-delimited token of the line is the ROM filename.
            const size_t a = line.find_first_not_of(" \t\r");
            if (a != std::string::npos) {
               const size_t b = line.find_first_of(" \t\r", a);
               const std::string name = line.substr(a, b == std::string::npos ? std::string::npos : b - a);
               if (!name.empty() && name != "NOT") {
                  if (!g_romLoadMissing.empty()) g_romLoadMissing += ", ";
                  g_romLoadMissing += name;
               }
            }
         }
         if (nl == std::string::npos) break;
         start = nl + 1;
      }
   }
   if (logLevel >= 2) PLOGE.printf("[pinmame-gen] %s", buf);
   else               PLOGI.printf("[pinmame-gen] %s", buf);
}

} // namespace

VPINBALLAPI int VPinballGenerateNVRAM(const char* romName, const char* pinmamePath, int maxSeconds)
{
   if (!romName || !pinmamePath)
      return 0;
   if (maxSeconds <= 0)
      maxSeconds = 30;

   g_romLoadFatal = false;
   g_romLoadMissing.clear();

   void* lib = OpenPinmame();
   if (!lib) {
      PLOGE.printf("VPinballGenerateNVRAM: dlopen(libpinmame.so) failed: %s", dlerror());
      return 0;
   }

   auto SetConfig    = (pm_setconfig_t)   dlsym(lib, "PinmameSetConfig");
   auto Run          = (pm_run_t)         dlsym(lib, "PinmameRun");
   auto Stop         = (pm_stop_t)        dlsym(lib, "PinmameStop");
   auto IsRunning    = (pm_isrunning_t)   dlsym(lib, "PinmameIsRunning");
   auto ChangedNVRAM = (pm_changednvram_t)dlsym(lib, "PinmameGetChangedNVRAM");
   auto HardwareGen  = (pm_hwgen_t)       dlsym(lib, "PinmameGetHardwareGen");  // optional: WPC stop rule
   if (!SetConfig || !Run || !Stop) {
      PLOGE.printf("VPinballGenerateNVRAM: missing libpinmame symbols");
      ClosePinmame(lib);
      return 0;
   }

   if (IsRunning && IsRunning()) {
      PLOGE.printf("VPinballGenerateNVRAM: PinMAME already running; aborting (rom=%s)", romName);
      ClosePinmame(lib);
      return 0;
   }

   PmConfig cfg;
   memset(&cfg, 0, sizeof(cfg));          // callbacks NULL — headless, state pulled not pushed
   cfg.audioFormat = 0;                   // INT16
   cfg.sampleRate  = 48000;
   cfg.cb_OnLogMessage = (void*)&PmGenLog;  // surface ROM-load / boot logs to logcat
   strncpy(cfg.vpmPath, pinmamePath, PM_MAX_PATH - 1);
   // libpinmame composes <vpmPath>/roms, <vpmPath>/nvram — match the plugin's
   // trailing-separator path so ROM/NVRAM dirs resolve identically.
   {
      size_t len = strlen(cfg.vpmPath);
      if (len > 0 && len < (size_t)(PM_MAX_PATH - 1) && cfg.vpmPath[len - 1] != '/') {
         cfg.vpmPath[len] = '/';
         cfg.vpmPath[len + 1] = '\0';
      }
   }
   SetConfig(&cfg);
   // libpinmame's start-up values. A table's script can change them (Controller.HandleMechanics),
   // and where the engine outlives a table (iOS) that would carry over to this boot.
   if (auto SetHandleKeyboard = (pm_setint_t)dlsym(lib, "PinmameSetHandleKeyboard"))
      SetHandleKeyboard(0);
   if (auto SetHandleMechanics = (pm_setint_t)dlsym(lib, "PinmameSetHandleMechanics"))
      SetHandleMechanics(0xFF);
   if (auto SetSoundMode = (pm_setint_t)dlsym(lib, "PinmameSetSoundMode"))
      SetSoundMode(0);                    // PINMAME_SOUND_MODE_DEFAULT

   PLOGI.printf("VPinballGenerateNVRAM: headless boot rom=%s path=%s maxSeconds=%d", romName, pinmamePath, maxSeconds);
   const int status = Run(romName);
   if (status != 0) {                     // != PINMAME_STATUS_OK
      PLOGE.printf("VPinballGenerateNVRAM: PinmameRun failed status=%d rom=%s", status, romName);
      Stop();                             // no-op if no game thread
      ClosePinmame(lib);
      // GAME_NOT_FOUND (2): the rom name isn't a real PinMAME driver (e.g. a vpx
      // cGameName that doesn't map to a romset) — permanent, so signal the caller
      // to mark it no-NVRAM and never retry. Other failures (config/already-running)
      // are transient: return 0 so the caller retries next launch.
      return (status == 2) ? 2 : 0;
   }

   // Completion heuristic (adaptive, not a fixed timer). PinmameGetChangedNVRAM
   // returns the number of NVRAM bytes that changed since the last poll, or -1 when
   // the game has no nvram_handler / NVRAM isn't available yet.
   //
   // The valid <rom>.nv is written during the ROM's boot RAM-clear + factory-default
   // init, which shows up as ONE big burst (observed: ~1560 bytes for Jurassic Park,
   // ~521 for Space Station). After that the game runs (attract / a long mech
   // diagnostic) and keeps writing working-RAM that PinMAME dumps as NVRAM — JP sits
   // at ~40-65 bytes/poll for as long as it runs. Those steady writes are NOT init,
   // so we must NOT wait for them to stop (JP never goes quiet). Instead we anchor on
   // the burst: stop a grace period after the LAST big-burst write (> burstThreshold,
   // set well above any runtime spike). A quiet-settle path still covers small/quiet
   // ROMs that have no big burst, a no-NVRAM probe bails ROMs with no handler, and
   // maxSeconds is a final runaway backstop. Per-second counts are logged for tuning.
   //
   // WPC (Williams/Bally 1990-99) replaces those timing rules: every WPC ROM keeps
   // its settings, audits and high scores at 0x1800-0x1FFF of the .nv (WPC RAM),
   // and this only runs with no .nv on disk, where PinMAME starts that RAM at 0xFF
   // (wpc.c NVRAM_HANDLER). So the factory setup shows as that block filling: stop
   // once it holds wpcSettingsMin set bytes (not 0x00/0xFF) and has had no write
   // for wpcQuietMs. The timing rules stop too early on WPC-95: Cirqus Voltaire
   // (cv_20hc) clears RAM at 0.5 s (the "burst"), self-tests to 8.5 s and writes
   // its settings at 8.75-9.5 s, so a stop at 8.5 s saved a blank file and the
   // real boot looped on FACTORY SETTINGS RESTORED. Checked on 44 WPC ROMs, all
   // generations from WPCALPHA_2 to WPC95 (tools/nvram-testbed in the app repo).
   // If the block has not filled by wpcFallbackMs (an untested ROM), the timing
   // rules take over.
   constexpr int wpcSettingsLo = 0x1800;
   constexpr int wpcSettingsHi = 0x2000;
   const int wpcSettingsMin = 128;      // blank file: 2 set bytes (PinMAME's clock); set-up file: 337+
   const int wpcQuietMs = 1000;
   const int wpcFallbackMs = 30000;
   uint8_t wpcSettings[wpcSettingsHi - wpcSettingsLo];
   memset(wpcSettings, 0xFF, sizeof(wpcSettings));
   uint64_t hwGen = 0;                  // read once the game is fully started
   int wpcSet = 0;                      // bytes of the settings block that are set
   int wpcLastWriteMs = -1;
   bool wpcSettled = false;
   PmNvramState* buf = ChangedNVRAM
      ? (PmNvramState*)malloc(sizeof(PmNvramState) * (size_t)PM_CORE_MAXNVRAM)
      : nullptr;
   const int pollMs = 250;
   const int minRunMs = 8000;          // never stop before this
   const int burstThreshold = 256;     // > this many changed bytes/poll = init burst (runtime stays well below)
   const int postBurstGraceMs = 8000;  // stop this long after the last init-burst write
   const int settleWindowMs = 5000;    // (fallback) writes <= settledThreshold this long => settled
   const int settledThreshold = 32;    // (fallback) quiet level for ROMs with no big burst
   const int noNvramProbeMs = 18000;   // NVRAM never seen by here => ROM has no handler
   int elapsedMs = 0;
   int settledMs = 0;
   int logAccumMs = 0;
   int peak = 0;
   int lastChanged = -1;
   int lastBurstMs = -1;               // elapsed at the last poll exceeding burstThreshold
   bool sawNvram = false;
   bool noNvram = false;
   while (elapsedMs < maxSeconds * 1000) {
      SDL_Delay(pollMs);
      elapsedMs += pollMs;
      // ROM files missing/corrupt: PinMAME logged that it cannot run the game.
      // No NVRAM will ever appear, so bail immediately instead of waiting out the
      // no-NVRAM probe window. The caller surfaces this as a "corrupt ROM" warning.
      if (g_romLoadFatal)
         break;
      // Cancelled: the .nv PinMAME writes on Stop may be half set up; the caller deletes it.
      if (g_genCancelled)
         break;
      // PinmameRun flips the running flag to 2 ("Starting") synchronously, BEFORE the
      // game thread has loaded the ROM and built the machine's memory map. PinMAME's
      // own guard is only `if (!_isRunning)`, which passes while state==2, so polling
      // NVRAM in that window calls the ROM's nvram_handler against not-yet-initialized
      // emulated memory and segfaults — reliably on large/slow romsets (e.g. Stern SAM
      // like acd_170h, whose ~99MB load keeps state==2 well past the first 250ms poll).
      // Only poll once FULLY started (IsRunning(): 0=stopped, 1=started, 2=starting).
      // If the symbol is missing, fall back to the old unconditional poll.
      int changed = -1;
      const bool started = !IsRunning || IsRunning() == 1;
      if (started && buf && ChangedNVRAM)
         changed = ChangedNVRAM(buf);
      // PinmameGetHardwareGen reads core_gameData, so only once fully started.
      if (hwGen == 0 && HardwareGen && IsRunning && IsRunning() == 1)
         hwGen = HardwareGen();
      for (int i = 0; i < changed; ++i) {
         const int no = buf[i].nvramNo;   // offset into the .nv image
         if (no < wpcSettingsLo || no >= wpcSettingsHi)
            continue;
         uint8_t& v = wpcSettings[no - wpcSettingsLo];
         const bool was = v != 0x00 && v != 0xFF;
         v = buf[i].currStat;
         const bool now = v != 0x00 && v != 0xFF;
         wpcSet += (int)now - (int)was;
         wpcLastWriteMs = elapsedMs;
      }
      lastChanged = changed;
      if (changed >= 0) {
         sawNvram = true;
         if (changed > peak) peak = changed;
         if (changed > burstThreshold) lastBurstMs = elapsedMs;
         if (changed <= settledThreshold) settledMs += pollMs; else settledMs = 0;
      }
      logAccumMs += pollMs;
      if (logAccumMs >= 1000) {
         logAccumMs = 0;
         PLOGI.printf("VPinballGenerateNVRAM: t=%ds changed=%d peak=%d lastBurstMs=%d settledMs=%d wpcSet=%d",
                      elapsedMs / 1000, lastChanged, peak, lastBurstMs, settledMs, wpcSet);
      }
      // No NVRAM ever appeared -> ROM has no nvram_handler; don't wait out the cap.
      if (!sawNvram && elapsedMs >= noNvramProbeMs) {
         noNvram = true;
         break;
      }
      if ((hwGen & PM_GEN_WPC_ANY) != 0 && elapsedMs < wpcFallbackMs) {
         // WPC: the settings block is written and has gone quiet.
         if (wpcSet >= wpcSettingsMin && (elapsedMs - wpcLastWriteMs) >= wpcQuietMs) {
            wpcSettled = true;
            break;
         }
      }
      else if (elapsedMs >= minRunMs) {
         // Primary: saw the big init burst and a grace has passed since the last one.
         if (lastBurstMs >= 0 && (elapsedMs - lastBurstMs) >= postBurstGraceMs)
            break;
         // Fallback (no big burst, e.g. small NVRAM): writes went quiet for the window.
         if (sawNvram && lastBurstMs < 0 && settledMs >= settleWindowMs)
            break;
      }
   }
   if (buf)
      free(buf);

   const bool cancelled = g_genCancelled;
   PLOGI.printf("VPinballGenerateNVRAM: stopping after %dms (sawNvram=%d noNvram=%d romFatal=%d cancelled=%d peak=%d lastBurstMs=%d hwGen=0x%llx wpcSet=%d wpcSettled=%d) rom=%s",
                elapsedMs, (int)sawNvram, (int)noNvram, (int)g_romLoadFatal, (int)cancelled, peak, lastBurstMs,
                (unsigned long long)hwGen, wpcSet, (int)wpcSettled, romName);
   Stop();                                // joins emulation thread -> flushes <rom>.nv
   ClosePinmame(lib);
   // 3 = ROM_INCOMPLETE: required ROM files are missing/corrupt (PinMAME could
   // not run the game). Distinct from 1 (ran; .nv may or may not exist) so the
   // caller can warn the user instead of marking the ROM no-NVRAM.
   if (g_romLoadFatal)
      return 3;
   // 4 = cancelled before the NVRAM settled.
   return cancelled ? 4 : 1;
}

VPINBALLAPI void VPinballSetGenerateNVRAMCancelled(int cancelled)
{
   g_genCancelled = cancelled != 0;
}

VPINBALLAPI const char* VPinballGetLastRomLoadError()
{
   // Comma-joined list of ROM files PinMAME reported NOT FOUND during the last
   // VPinballGenerateNVRAM boot, or "" if none. Diagnostics only.
   return g_romLoadMissing.c_str();
}

VPINBALLAPI VPINBALL_STATUS VPinballResetTable()
{
   return VPinballLib::VPinballLib::Instance().ResetTable();
}

// Payload shape must match the PinMAME plugin's PinMAMESwitchSet struct.
namespace {
struct VPinballSwitchSet {
   int switchNum;
   int state;
   int handled;
};
}

VPINBALLAPI VPINBALL_STATUS VPinballSetSwitch(int switchNum, int state)
{
   auto& msgApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   const unsigned int msgId = msgApi.GetMsgID("VPINBALL", "SET_SWITCH");
   VPinballSwitchSet s { switchNum, state, 0 };
   msgApi.BroadcastMsg(0, msgId, &s);
   msgApi.ReleaseMsgID(msgId);
   return s.handled ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

// Payload shape must match the PinMAME plugin's PinMAMESwitchGet struct.
namespace {
struct VPinballSwitchGet {
   int switchNum;
   int value;
   int handled;
};
}

VPINBALLAPI int VPinballGetSwitch(int switchNum)
{
   auto& msgApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   const unsigned int msgId = msgApi.GetMsgID("VPINBALL", "GET_SWITCH");
   VPinballSwitchGet g { switchNum, 0, 0 };
   msgApi.BroadcastMsg(0, msgId, &g);
   msgApi.ReleaseMsgID(msgId);
   return g.handled ? g.value : -1;
}

