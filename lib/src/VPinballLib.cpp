// license:GPLv3+

#include "core/stdafx.h"

#include "core/TableDB.h"
#include "core/VPXPluginAPIImpl.h"
#include "core/extern.h"
#include "core/versus/VersusLink.h"
#include "VPinballLib.h"
#include "ScorePanel.h"
#include "VPXProgress.h"
#include "WebServer.h"

#include <zip.h>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <thread>
#include <set>
#include <map>
#include <queue>
#include <mutex>
#include <vector>
#include <cstdint>
#include <nlohmann/json.hpp>

#ifdef __ANDROID__
// Replay export render target, defined in src/renderer/RenderDevice.cpp
extern void* g_replayExportNwh;
extern int g_replayExportWidth;
extern int g_replayExportHeight;
#endif

#if defined(__APPLE__) && TARGET_OS_IOS
// Replay export frame sink (iOS), defined in src/renderer/RenderDevice.cpp
extern std::atomic<VPinballReplayFrameCallback> g_replayExportFrameSink;
extern std::atomic<unsigned int> g_replayExportFramesDelivered;
#endif

#ifdef ENABLE_BGFX
#include "bgfx/bgfx.h"
#endif

#ifdef __APPLE__
#include "VPinballLib_iOS.h"
#endif


MSGPI_EXPORT void MSGPIAPI AlphaDMDPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI AlphaDMDPluginUnload();
MSGPI_EXPORT void MSGPIAPI B2SPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI B2SPluginUnload();
MSGPI_EXPORT void MSGPIAPI B2SLegacyPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI B2SLegacyPluginUnload();
MSGPI_EXPORT void MSGPIAPI DOFPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI DOFPluginUnload();
MSGPI_EXPORT void MSGPIAPI DMDUtilPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI DMDUtilPluginUnload();
MSGPI_EXPORT void MSGPIAPI FlexDMDPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI FlexDMDPluginUnload();
MSGPI_EXPORT void MSGPIAPI PinMAMEPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI PinMAMEPluginUnload();
MSGPI_EXPORT void MSGPIAPI PUPPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI PUPPluginUnload();
MSGPI_EXPORT void MSGPIAPI RemoteControlPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI RemoteControlPluginUnload();
MSGPI_EXPORT void MSGPIAPI ScoreViewPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI ScoreViewPluginUnload();
MSGPI_EXPORT void MSGPIAPI SerumPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI SerumPluginUnload();
MSGPI_EXPORT void MSGPIAPI VNIPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI VNIPluginUnload();
MSGPI_EXPORT void MSGPIAPI WMPPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI WMPPluginUnload();
MSGPI_EXPORT void MSGPIAPI UpscaleDMDPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI UpscaleDMDPluginUnload();
#ifdef HAS_VPMU_PLUGIN
MSGPI_EXPORT void MSGPIAPI VPMUPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api);
MSGPI_EXPORT void MSGPIAPI VPMUPluginUnload();
#endif

// Global storage for PUP video source dimensions (updated by PUP plugin during render)
static std::atomic<int> g_pupVideoSourceWidth{0};
static std::atomic<int> g_pupVideoSourceHeight{0};

extern "C" void SetPUPVideoSourceSize(int width, int height)
{
   g_pupVideoSourceWidth = width;
   g_pupVideoSourceHeight = height;
}

// The ScoreView box shared by a score display and a PuP video (ScorePanel.h). Written by the
// plugins on the render thread, read by the app's threads through GetScoreViewSourceSize.
static std::mutex g_scorePanelMutex;
static ScorePanel::Panel g_scorePanel;

extern "C" void SetScorePanelVideoSize(int width, int height)
{
   {
      std::lock_guard<std::mutex> lock(g_scorePanelMutex);
      g_scorePanel.SetVideo(width, height);
   }
   // The app hears of the new shape from SetScoreViewDrawn, after this frame's render.
}

extern "C" float GetScorePanelVideoShare()
{
   std::lock_guard<std::mutex> lock(g_scorePanelMutex);
   return g_scorePanel.GetVideoShare();
}

extern "C" bool ScoreViewHasScore()
{
   std::lock_guard<std::mutex> lock(g_scorePanelMutex);
   return g_scorePanel.HasScore();
}

// Whether a PUP pack is loaded for the current table (set by the PUP plugin at load via
// SetPUPPackActive, independent of rendering). When a pack is present the PUP video is the
// authoritative DMD, so ReelDmd defers its EM-reel / char-display composite to it. A
// render-time signal does NOT work here: while ReelDmd holds the ScoreView the PUP never
// renders into it, so its video source size never gets set. Tables with no pupvideos/<rom>
// folder leave this false and the reels render as usual.
static std::atomic<bool> g_pupPackActive{false};
extern "C" void SetPUPPackActive(bool active)
{
   g_pupPackActive = active;
   std::lock_guard<std::mutex> lock(g_scorePanelMutex);
   g_scorePanel.SetPackActive(active);
}
extern "C" bool IsPUPActive()
{
   return g_pupPackActive.load();
}

// ScoreView's currently-resolved source pixel size, pushed by the ScoreView
// plugin each render (mirrors the PUP video-size pattern above). 0 = nothing
// resolved (render disabled / no matching source).
static std::atomic<int> g_scoreViewSourceWidth{0};
static std::atomic<int> g_scoreViewSourceHeight{0};

extern "C" void SetScoreViewSourceSize(int width, int height)
{
   g_scoreViewSourceWidth = width;
   g_scoreViewSourceHeight = height;
   std::lock_guard<std::mutex> lock(g_scorePanelMutex);
   g_scorePanel.SetScore(width, height);
}

// What drew into the ScoreView window on the last frame, recorded by the renderer
// (Renderer::RenderAncillaryWindow) while the window is on. Every kind of score display
// goes through one of its renderers, the first that draws winning:
//   - the ScoreView plugin: PinMAME DMDs and segment displays, FlexDMD / UltraDMD /
//     AlphaDMD, EM score reels (its size: SetScoreViewSourceSize);
//   - a PuP pack's DMD screen (its size: SetPUPVideoSourceSize);
//   - a directb2s file's DMD section, B2S or B2SLegacyDMD (its size: the source size it
//     set on the render context);
//   - nothing, for a table that shows its score on the playfield itself.
// The host's panel takes the shape of what actually drew, and with nothing drawn the
// renderer leaves the panel out entirely, so no empty black box shows over the table.
enum ScoreViewDrawer : int { SV_DRAWER_NONE = 0, SV_DRAWER_SCOREVIEW, SV_DRAWER_PUP, SV_DRAWER_OTHER };
static std::atomic<int> g_scoreViewDrawer{SV_DRAWER_NONE};
static std::atomic<int> g_scoreViewDrawnWidth{0};
static std::atomic<int> g_scoreViewDrawnHeight{0};
static std::atomic<int> g_scoreViewLastNotifiedWidth{0};
static std::atomic<int> g_scoreViewLastNotifiedHeight{0};

// The source size of what drew last frame; 0x0 when nothing drew, or when what drew has
// not reported a size yet (a PuP screen before its first video).
static void ResolveScoreViewSourceSize(int& width, int& height)
{
   width = height = 0;
   switch (g_scoreViewDrawer.load())
   {
   case SV_DRAWER_SCOREVIEW:
      // With a PuP video above the score (ScorePanel.h, drawn in the same window), the shape of
      // the two together.
      {
         std::lock_guard<std::mutex> lock(g_scorePanelMutex);
         const ScorePanel::Size combined = g_scorePanel.GetSize();
         width = combined.w;
         height = combined.h;
      }
      if (width <= 0 || height <= 0)
      {
         width = g_scoreViewSourceWidth.load();
         height = g_scoreViewSourceHeight.load();
      }
      break;
   case SV_DRAWER_PUP:
      width = g_pupVideoSourceWidth.load();
      height = g_pupVideoSourceHeight.load();
      break;
   case SV_DRAWER_OTHER:
      width = g_scoreViewDrawnWidth.load();
      height = g_scoreViewDrawnHeight.load();
      break;
   default: break;
   }
   if (width <= 0 || height <= 0)
      width = height = 0;
}

// Fires VPINBALL_EVENT_SCOREVIEW_SOURCE_SIZE when that size changes to a new non-zero
// value, so the app re-fits its panel to a display that appears late (a PuP video, a
// FlexDMD started by the script) or changes shape. Runs once per frame on the render
// thread: a few atomic loads and one compare. No payload: the app re-queries
// VPinballGetScoreViewSourceSize. Transitions to 0x0 are not reported: nothing is drawn
// then, and the next real size re-fits the panel anyway.
static void NotifyScoreViewSourceSizeIfChanged()
{
   int w, h;
   ResolveScoreViewSourceSize(w, h);
   if (w <= 0 || h <= 0)
      return;
   if (w == g_scoreViewLastNotifiedWidth.load() && h == g_scoreViewLastNotifiedHeight.load())
      return;
   g_scoreViewLastNotifiedWidth = w;
   g_scoreViewLastNotifiedHeight = h;
   VPinballLib::VPinballLib::SendEvent(VPINBALL_EVENT_SCOREVIEW_SOURCE_SIZE, nullptr);
}

// Called by the renderer after each frame's ScoreView window render: the id of the
// renderer that drew (nullptr: none did) and the source size it set on the context.
extern "C" void SetScoreViewDrawn(const char* rendererId, float srcWidth, float srcHeight)
{
   int drawer = SV_DRAWER_NONE;
   if (rendererId != nullptr)
   {
      if (strcmp(rendererId, "ScoreView") == 0)
         drawer = SV_DRAWER_SCOREVIEW;
      else if (strcmp(rendererId, "PUP") == 0)
         drawer = SV_DRAWER_PUP;
      else
         drawer = SV_DRAWER_OTHER;
   }
   g_scoreViewDrawer = drawer;
   g_scoreViewDrawnWidth = drawer == SV_DRAWER_OTHER ? static_cast<int>(srcWidth) : 0;
   g_scoreViewDrawnHeight = drawer == SV_DRAWER_OTHER ? static_cast<int>(srcHeight) : 0;
   NotifyScoreViewSourceSizeIfChanged();
}

// Whether anything drew into the ScoreView window on the last frame. When nothing did,
// the renderer skips the window's opaque black fill.
extern "C" bool IsScoreViewDrawn()
{
   return g_scoreViewDrawer.load() != SV_DRAWER_NONE;
}

// Whether the ScoreView is currently rendering the live EM reel / char-display image
// (its chosen layout is the reel-only Image layout) rather than a real PinMAME DMD or
// segment display. Pushed by the ScoreView plugin every render. The host uses this to
// decide whether to skip the ScoreView window's opaque black fill: skip ONLY when the
// translucent reel panel is actually on screen. A plain "a reel image exists" test
// (GetReelImage) is wrong for a table that ALSO carries decorative DispReels - ReelDmd
// composites them, so a reel image exists, but the ScoreView may have picked a real
// segment/DMD display that must keep its black backing (e.g. Alien Poker, Ali).
static std::atomic<bool> g_scoreViewReelActive{false};

extern "C" void SetScoreViewReelActive(bool active)
{
   g_scoreViewReelActive = active;
}

extern "C" bool IsScoreViewReelActive()
{
   return g_scoreViewReelActive.load();
}

// Forgets the last table's score display. Android plays each table in a new process, so
// these start at zero there; on iOS every table plays in the app's process, and the last
// table's sizes would shape the next one's panel (a PuP size for a table with no PuP) or
// swallow its first size event (the same 128x32 as the table before).
static void ResetScoreViewSources()
{
   g_pupVideoSourceWidth = 0;
   g_pupVideoSourceHeight = 0;
   g_scoreViewSourceWidth = 0;
   g_scoreViewSourceHeight = 0;
   g_scoreViewDrawer = SV_DRAWER_NONE;
   g_scoreViewDrawnWidth = 0;
   g_scoreViewDrawnHeight = 0;
   g_scoreViewLastNotifiedWidth = 0;
   g_scoreViewLastNotifiedHeight = 0;
   g_scoreViewReelActive = false;
   std::lock_guard<std::mutex> lock(g_scorePanelMutex);
   g_scorePanel = ScorePanel::Panel {};
}

// Reel-image channel: lets ReelDmd (logic thread) hand a composited, tightly
// packed w*h*4 sRGBA image of the active table's score reels to the ScoreView
// plugin (render thread). Mirrors the SetScoreViewSourceSize pattern above but
// carries pixel data, so a mutex (not a plain atomic) guards the buffer. The
// version counter lets the reader skip re-uploading an unchanged image.
//
// RGBA (not RGB): the score digits are opaque (a=255) while the surround panel
// is semi-transparent, so on screen the table shows through behind the reels.
// The physical-DMD consumer (DMDUtilPlugin) flattens the alpha over black, so a
// real DMD/LED device still gets a clean opaque digits-on-black frame.
static std::mutex g_reelImageMutex;
static std::vector<uint8_t> g_reelImageRGBA; // tightly packed w*h*4 sRGBA
static int g_reelImageW = 0, g_reelImageH = 0;
static uint64_t g_reelImageVersion = 0; // bumped on each update (set or clear)

extern "C" void SetReelImage(int width, int height, const uint8_t* rgba)
{
   std::lock_guard<std::mutex> lk(g_reelImageMutex);
   if (width <= 0 || height <= 0 || rgba == nullptr)
   {
      g_reelImageW = g_reelImageH = 0;
      g_reelImageRGBA.clear();
      g_reelImageVersion++;
      return;
   }
   g_reelImageRGBA.assign(rgba, rgba + (size_t)width * height * 4);
   g_reelImageW = width;
   g_reelImageH = height;
   g_reelImageVersion++;
}

// Returns true and fills the out-params if a reel image is currently active.
// Copies into the caller-provided vector under the lock so the render thread
// never touches the writer's buffer directly. All one statically-linked C++
// module, so passing std::vector* across the extern "C" boundary is safe.
extern "C" bool GetReelImage(int* width, int* height, uint64_t* version, std::vector<uint8_t>* out)
{
   std::lock_guard<std::mutex> lk(g_reelImageMutex);
   if (g_reelImageW <= 0 || g_reelImageH <= 0)
      return false;
   if (width)
      *width = g_reelImageW;
   if (height)
      *height = g_reelImageH;
   if (version)
      *version = g_reelImageVersion;
   if (out)
      *out = g_reelImageRGBA;
   return true;
}

// Global storage for app's internal files path (set from Android/Java side)
static std::string g_internalFilesPath;
static std::mutex g_internalFilesPathMutex;

extern "C" void VPinballSetInternalPath(const char* path)
{
   std::lock_guard<std::mutex> lock(g_internalFilesPathMutex);
   g_internalFilesPath = path ? path : "";
   PLOGI.printf("VPinballLib: Internal path set to: %s", g_internalFilesPath.c_str());
}

extern "C" const char* VPinballGetInternalPath()
{
   std::lock_guard<std::mutex> lock(g_internalFilesPathMutex);
   return g_internalFilesPath.empty() ? nullptr : g_internalFilesPath.c_str();
}

// Two stored paths for the WebServer file-browser root toggle. The host
// (Android) registers both at init: the user library path (tables/, pinmame/,
// music/, pupvideos/) and the advanced/internal path (bundled assets/, scripts/,
// plugins/, VPinballX.ini, logs).
//
// VPinball::GetPrefPath defaults to the library path; the WebServer can flip
// the active root at runtime by calling VPinballSetActiveWebRoot, which the
// /setroot?type=library|advanced endpoint in WebServer.cpp invokes.
//
// Pre-init: GetDefaultPrefPath() reads g_libraryPath via VPinballGetWebLibraryPath
// so the constructor seeds m_myPrefPath correctly.
// Post-init: VPinballSetActiveWebRoot calls g_pvp->SetPrefPath() so subsequent
// file-browser requests use the new root immediately.
static std::string g_libraryPath;
static std::string g_advancedPath;
static std::mutex g_webPathMutex;

extern "C" void VPinballSetWebLibraryPath(const char* path)
{
   std::lock_guard<std::mutex> lock(g_webPathMutex);
   g_libraryPath = path ? path : "";
   PLOGI.printf("VPinballLib: Web library path set to: %s", g_libraryPath.c_str());
}

extern "C" void VPinballSetWebAdvancedPath(const char* path)
{
   std::lock_guard<std::mutex> lock(g_webPathMutex);
   g_advancedPath = path ? path : "";
   PLOGI.printf("VPinballLib: Web advanced path set to: %s", g_advancedPath.c_str());
}

extern "C" const char* VPinballGetWebLibraryPath()
{
   std::lock_guard<std::mutex> lock(g_webPathMutex);
   return g_libraryPath.empty() ? nullptr : g_libraryPath.c_str();
}

extern "C" const char* VPinballGetWebAdvancedPath()
{
   std::lock_guard<std::mutex> lock(g_webPathMutex);
   return g_advancedPath.empty() ? nullptr : g_advancedPath.c_str();
}

// Active web-server browse root, kept SEPARATE from g_pvp->m_myPrefPath. The
// previous design called g_pvp->SetPrefPath() so the WebServer's BuildPrefPath
// would route file ops at the user library — but m_myPrefPath is also where
// VPinballX.ini, vpinball.log, and user/ get written, so the side effect was
// those files leaking into the user's tables folder. WebServer now reads
// g_activeWebRoot directly via VPinballGetActiveWebRoot.
static std::string g_activeWebRoot;

// type 0 = library, type 1 = advanced.
extern "C" void VPinballSetActiveWebRoot(int type)
{
   std::lock_guard<std::mutex> lock(g_webPathMutex);
   g_activeWebRoot = (type == 1) ? g_advancedPath : g_libraryPath;
   PLOGI.printf("VPinballLib: Active web root set to %s (type=%d)", g_activeWebRoot.c_str(), type);
}

extern "C" const char* VPinballGetActiveWebRoot()
{
   std::lock_guard<std::mutex> lock(g_webPathMutex);
   if (g_activeWebRoot.empty()) {
      // Default to library path on first read.
      g_activeWebRoot = g_libraryPath;
   }
   return g_activeWebRoot.empty() ? nullptr : g_activeWebRoot.c_str();
}

namespace VPinballLib {

VPinballLib::VPinballLib()
{
}

VPinballLib::~VPinballLib()
{
}

int VPinballLib::AppInit(int argc, char** argv)
{
   if (g_isAndroid)
      SDL_SetHint(SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, "1");

   if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
      return 0;

   if (g_isIOS) {
      SDL_PropertiesID props = SDL_CreateProperties();
      SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "Visual Pinball Player");
      SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
      m_pWindow = SDL_CreateWindowWithProperties(props);
      SDL_DestroyProperties(props);

      if (!m_pWindow)
         return 0;

      #ifdef __APPLE__
         if (!InitIOS(m_pWindow))
            return 0;
      #endif
   }

   if (g_isAndroid)
      MsgPI::MsgPluginManager::GetInstance().UpdateAPIThread();

   return 1;
}

// Game thread only: it runs the table's script
void VPinballLib::ApplyPlayState(const bool play)
{
   if (!g_pplayer)
      return;
   if (play && g_pplayer->m_audioPlayer)
      g_pplayer->m_audioPlayer->LogPlaying("resume, before");
   g_pplayer->SetPlayState(play);
   if (!play && g_pplayer->m_audioPlayer)
      g_pplayer->m_audioPlayer->LogPlaying("pause");
}

void VPinballLib::AppIterate()
{
   // Before the suspend check below: a table paused because the app goes to the background still hears of it
   m_playStateRequest.Take(&ApplyPlayState);

   // Check if we're suspended (surface destroyed, app in background)
   if (m_suspended.load()) {
      // Signal that we've acknowledged the suspend request
      if (!m_suspendAcknowledged.load()) {
         PLOGI << "AppIterate: Acknowledging suspend request";

         // Discard any pending bgfx draw calls so nothing new is submitted.
         // IMPORTANT: Do NOT call bgfx::frame() here. frame() presents to the Vulkan
         // swapchain, and Android may already be invalidating the surface during onPause,
         // causing a SIGSEGV.
#ifdef ENABLE_BGFX
         if (g_pplayer && g_pplayer->m_renderer && g_pplayer->m_renderer->m_renderDevice) {
            PLOGI << "AppIterate: Discarding pending bgfx draw calls";
            bgfx::discard();
            PLOGI << "AppIterate: bgfx draw calls discarded";
         }
#endif

         // Wait for bgfx's internal render thread to finish presenting the last game frame.
         // Without this delay, VPinballPause() returns immediately, onPause() completes,
         // and Android destroys the Vulkan surface while in-flight presentation is still
         // pending in the driver — causing SIGSEGV in vulkan.adreno.so.
         // This sleep delays the acknowledge, which delays VPinballPause() return on the
         // main thread, which delays surface destruction, giving the GPU time to finish.
         PLOGI << "AppIterate: Waiting for GPU to finish last frame presentation";
         std::this_thread::sleep_for(std::chrono::milliseconds(100));
         PLOGI << "AppIterate: GPU wait complete";

         m_suspendAcknowledged.store(true);
         m_suspendCV.notify_all();
      }
      // Don't render while suspended - the surface may be invalid
      return;
   }

   if (m_gameLoop) {
      m_gameLoop();

      if (g_pplayer && (g_pplayer->GetCloseState() == Player::CS_PLAYING
         || g_pplayer->GetCloseState() == Player::CS_USER_INPUT))
         return;

      CComObject<PinTable>* pActiveTable = g_pvp->GetActiveTable();

      if (g_pplayer->GetCloseState() == Player::CS_CLOSE_CAPTURE_SCREENSHOT) {
         if (m_captureInProgress)
            return;

         std::filesystem::path tablePath(pActiveTable->m_filename);
         string imageFilename = tablePath.stem().string() + ".jpg";
         string imagePath = tablePath.parent_path().string() + PATH_SEPARATOR_CHAR + imageFilename;

         if (std::filesystem::exists(imagePath)) {
            g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
            return;
         }

         m_captureInProgress = true;

         g_pplayer->m_renderer->m_renderDevice->CaptureScreenshot(imagePath,
            [this, imagePath](bool success) {
               m_captureInProgress = false;

               if (success) {
                  PLOGI.printf("Screenshot saved: %s", imagePath.c_str());
               }
               else {
                  PLOGE.printf("Failed to save screenshot: %s", imagePath.c_str());
               }

               g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
            });

         return;
      }

      PLOGI.printf("Game Loop stopping, close state: %d", g_pplayer ? (int)g_pplayer->GetCloseState() : -1);

      m_gameLoop = nullptr;

      // The table settings may have been edited during play (camera, rendering, ...), so copy them back to the editor table's settings
      pActiveTable->m_settings.Load(g_pplayer->m_ptable->m_settings);
      pActiveTable->m_settings.SetModified(g_pplayer->m_ptable->m_settings.IsModified());

      delete g_pplayer;
      g_pplayer = nullptr;
      m_playStateRequest.Drop();

      PLOGI.printf("AppIterate: Closing table after player exit: %s", pActiveTable->m_filename.c_str());
      g_pvp->CloseTable(pActiveTable);
      PLOGI.printf("AppIterate: Table closed successfully");
   }
}

void VPinballLib::AppEvent(SDL_Event* event)
{
   std::lock_guard<std::mutex> lock(m_eventMutex);
   if (m_gameLoop)
      m_eventQueue.push(*event);
   else {
      while (!m_eventQueue.empty())
         m_eventQueue.pop();
   }
}

bool VPinballLib::PollAppEvent(SDL_Event& event)
{
   std::lock_guard<std::mutex> lock(m_eventMutex);
   if (m_eventQueue.empty())
      return false;

   event = m_eventQueue.front();
   m_eventQueue.pop();
   return true;
}

void VPinballLib::Init(VPinballEventCallback callback)
{
   SetEventCallback(callback);

   SDL_RunOnMainThread([](void* userdata) {
      auto* lib = static_cast<VPinballLib*>(userdata);

      g_pvp = new ::VPinball();
      g_pvp->SetLogicalNumberOfProcessors(SDL_GetNumLogicalCPUCores());
      g_pvp->m_settings.SetIniPath(g_pvp->GetPrefPath() + "VPinballX.ini");
      g_pvp->m_settings.Load(true);
      g_pvp->m_settings.SetVersion_VPinball(string(VP_VERSION_STRING_DIGITS), false);
      g_pvp->m_settings.Save();

      Logger::GetInstance()->Init();
      Logger::GetInstance()->SetupLogger(true);

      PLOGI << "VPX - " << VP_VERSION_STRING_FULL_LITERAL;
      PLOGI << "m_logicalNumberOfProcessors=" << g_pvp->GetLogicalNumberOfProcessors();
      PLOGI << "m_myPath=" << g_pvp->m_myPath;
      PLOGI << "m_myPrefPath=" << g_pvp->GetPrefPath();

      if (!DirExists(PATH_USER)) {
         std::error_code ec;
         if (std::filesystem::create_directory(PATH_USER, ec)) {
            PLOGI.printf("User path created: %s", PATH_USER.c_str());
         }
         else {
            PLOGE.printf("Unable to create user path: %s", PATH_USER.c_str());
         }
      }

      EditableRegistry::RegisterEditable<Ball>();
      EditableRegistry::RegisterEditable<Bumper>();
      EditableRegistry::RegisterEditable<Decal>();
      EditableRegistry::RegisterEditable<DispReel>();
      EditableRegistry::RegisterEditable<Flasher>();
      EditableRegistry::RegisterEditable<Flipper>();
      EditableRegistry::RegisterEditable<Gate>();
      EditableRegistry::RegisterEditable<Kicker>();
      EditableRegistry::RegisterEditable<Light>();
      EditableRegistry::RegisterEditable<LightSeq>();
      EditableRegistry::RegisterEditable<Plunger>();
      EditableRegistry::RegisterEditable<Primitive>();
      EditableRegistry::RegisterEditable<Ramp>();
      EditableRegistry::RegisterEditable<Rubber>();
      EditableRegistry::RegisterEditable<Spinner>();
      EditableRegistry::RegisterEditable<Surface>();
      EditableRegistry::RegisterEditable<Textbox>();
      EditableRegistry::RegisterEditable<Timer>();
      EditableRegistry::RegisterEditable<Trigger>();
      EditableRegistry::RegisterEditable<HitTarget>();
      EditableRegistry::RegisterEditable<PartGroup>();

      VPXPluginAPIImpl::GetInstance();

      RegisterStaticPlugins();

      for (const auto& plugin : MsgPI::MsgPluginManager::GetInstance().GetPlugins()) {
         if (lib->LoadValueBool("Plugin."s + plugin->m_id, "Enable", false))
            plugin->Load(&MsgPI::MsgPluginManager::GetInstance().GetMsgAPI());
      }

      lib->UpdateWebServer();
   }, this, true);
}

void VPinballLib::InitHeadless(VPinballEventCallback callback)
{
   SetEventCallback(callback);

   // Same initialization as Init() but runs directly without SDL_RunOnMainThread
   // Used when called from a Service context where SDL event loop isn't running

   g_pvp = new ::VPinball();
   g_pvp->SetLogicalNumberOfProcessors(SDL_GetNumLogicalCPUCores());
   g_pvp->m_settings.SetIniPath(g_pvp->GetPrefPath() + "VPinballX.ini");
   g_pvp->m_settings.Load(true);
   g_pvp->m_settings.SetVersion_VPinball(string(VP_VERSION_STRING_DIGITS), false);
   g_pvp->m_settings.Save();

   Logger::GetInstance()->Init();
   Logger::GetInstance()->SetupLogger(true);

   PLOGI << "VPX Headless - " << VP_VERSION_STRING_FULL_LITERAL;
   PLOGI << "m_logicalNumberOfProcessors=" << g_pvp->GetLogicalNumberOfProcessors();
   PLOGI << "m_myPath=" << g_pvp->m_myPath;
   PLOGI << "m_myPrefPath=" << g_pvp->GetPrefPath();

   if (!DirExists(PATH_USER)) {
      std::error_code ec;
      if (std::filesystem::create_directory(PATH_USER, ec)) {
         PLOGI.printf("User path created: %s", PATH_USER.c_str());
      }
      else {
         PLOGE.printf("Unable to create user path: %s", PATH_USER.c_str());
      }
   }

   EditableRegistry::RegisterEditable<Ball>();
   EditableRegistry::RegisterEditable<Bumper>();
   EditableRegistry::RegisterEditable<Decal>();
   EditableRegistry::RegisterEditable<DispReel>();
   EditableRegistry::RegisterEditable<Flasher>();
   EditableRegistry::RegisterEditable<Flipper>();
   EditableRegistry::RegisterEditable<Gate>();
   EditableRegistry::RegisterEditable<Kicker>();
   EditableRegistry::RegisterEditable<Light>();
   EditableRegistry::RegisterEditable<LightSeq>();
   EditableRegistry::RegisterEditable<Plunger>();
   EditableRegistry::RegisterEditable<Primitive>();
   EditableRegistry::RegisterEditable<Ramp>();
   EditableRegistry::RegisterEditable<Rubber>();
   EditableRegistry::RegisterEditable<Spinner>();
   EditableRegistry::RegisterEditable<Surface>();
   EditableRegistry::RegisterEditable<Textbox>();
   EditableRegistry::RegisterEditable<Timer>();
   EditableRegistry::RegisterEditable<Trigger>();
   EditableRegistry::RegisterEditable<HitTarget>();
   EditableRegistry::RegisterEditable<PartGroup>();

   VPXPluginAPIImpl::GetInstance();

   RegisterStaticPlugins();

   for (const auto& plugin : MsgPI::MsgPluginManager::GetInstance().GetPlugins()) {
      if (LoadValueBool("Plugin."s + plugin->m_id, "Enable", false))
         plugin->Load(&MsgPI::MsgPluginManager::GetInstance().GetMsgAPI());
   }

   UpdateWebServer();
   m_initialized = true;
}

void VPinballLib::UpdateEventCallback(VPinballEventCallback callback)
{
   PLOGD.printf("UpdateEventCallback called");
   SetEventCallback(callback);
}

void VPinballLib::Shutdown()
{
   PLOGI.printf("Shutdown called - cleaning up all state");

   // Stop player FIRST if running (player references table)
   if (g_pplayer) {
      PLOGI.printf("Stopping player");
      delete g_pplayer;
      g_pplayer = nullptr;
   }

   // Close any active table AFTER player is stopped
   if (g_pvp) {
      CComObject<PinTable>* pActiveTable = g_pvp->GetActiveTable();
      if (pActiveTable) {
         PLOGI.printf("Closing active table: %s", pActiveTable->m_filename.c_str());
         g_pvp->CloseTable(pActiveTable);
      }
   }

   // Unload all loaded plugins (only unload if actually loaded)
   PLOGI.printf("Unloading plugins");
   for (const auto& plugin : MsgPI::MsgPluginManager::GetInstance().GetPlugins()) {
      if (plugin->IsLoaded()) {
         PLOGI.printf("Unloading plugin: %s", plugin->m_id.c_str());
         plugin->Unload();
      }
   }

   // Delete VPinball instance
   if (g_pvp) {
      PLOGI.printf("Deleting VPinball instance");
      delete g_pvp;
      g_pvp = nullptr;
   }

   // Clear callback and state
   m_eventCallback = nullptr;
   m_gameLoop = nullptr;
   m_initialized = false;

   PLOGI.printf("Shutdown complete");
}

void VPinballLib::SetEventCallback(VPinballEventCallback callback)
{
   m_eventCallback = [callback](VPINBALL_EVENT event, void* data) -> void* {
      thread_local string jsonString;
      const char* jsonData = nullptr;

      if (data != nullptr) {
         nlohmann::json j;

         switch(event) {
            case VPINBALL_EVENT_LOADING_ITEMS:
            case VPINBALL_EVENT_LOADING_SOUNDS:
            case VPINBALL_EVENT_LOADING_IMAGES:
            case VPINBALL_EVENT_LOADING_FONTS:
            case VPINBALL_EVENT_LOADING_COLLECTIONS:
            case VPINBALL_EVENT_PRERENDERING: {
               ProgressData* progressData = (ProgressData*)data;
               j["progress"] = progressData->progress;
               jsonString = j.dump();
               jsonData = jsonString.c_str();
               break;
            }
            case VPINBALL_EVENT_RUMBLE: {
               RumbleData* rumbleData = (RumbleData*)data;
               j["lowFrequencyRumble"] = rumbleData->lowFrequencyRumble;
               j["highFrequencyRumble"] = rumbleData->highFrequencyRumble;
               j["durationMs"] = rumbleData->durationMs;
               jsonString = j.dump();
               jsonData = jsonString.c_str();
               break;
            }
            case VPINBALL_EVENT_SCRIPT_ERROR:
            case VPINBALL_EVENT_FATAL_ERROR: {
               ScriptErrorData* scriptErrorData = (ScriptErrorData*)data;
               j["error"] = (int)scriptErrorData->error;
               j["line"] = scriptErrorData->line;
               j["position"] = scriptErrorData->position;
               j["description"] = scriptErrorData->description;
               jsonString = j.dump();
               jsonData = jsonString.c_str();
               break;
            }
            case VPINBALL_EVENT_WEB_SERVER: {
               // WebServer::Stop fires this event with nullptr data to signal a
               // stop. Treat that as an empty URL rather than dereferencing null.
               WebServerData* webServerData = (WebServerData*)data;
               j["url"] = webServerData ? webServerData->url : "";
               jsonString = j.dump();
               jsonData = jsonString.c_str();
               break;
            }
            case VPINBALL_EVENT_WEB_UPLOAD: {
               WebUploadData* webUploadData = (WebUploadData*)data;
               if (webUploadData) {
                  j["folder"] = webUploadData->folder;
                  j["file"] = webUploadData->file;
                  j["bytesWritten"] = webUploadData->bytesWritten;
                  j["totalBytes"] = webUploadData->totalBytes;
               }
               jsonString = j.dump();
               jsonData = jsonString.c_str();
               break;
            }
            case VPINBALL_EVENT_GAME_WAIT: {
               GameWaitData* gameWaitData = (GameWaitData*)data;
               j["state"] = gameWaitData->state;
               j["text"] = gameWaitData->text;
               jsonString = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
               jsonData = jsonString.c_str();
               break;
            }
            case VPINBALL_EVENT_COMMAND: {
               CommandData* commandData = (CommandData*)data;
               j["command"] = commandData->command;
               j["data"] = commandData->data;
               jsonString = j.dump();
               jsonData = jsonString.c_str();
               break;
            }
            default:
               break;
         }
      }

      callback(event, jsonData);
      return nullptr;
   };
}

void VPinballLib::SendEvent(VPINBALL_EVENT event, void* data)
{
   auto callback = Instance().m_eventCallback;
   if (callback)
      callback(event, data);

   if (event == VPINBALL_EVENT_PLAYER_STARTED || event == VPINBALL_EVENT_PLAYER_CLOSED)
      WebServer::BroadcastStatus();
}

void VPinballLib::RegisterStaticPlugins()
{
   static constexpr struct {
      const char* id;
      void (*load)(uint32_t, const MsgPluginAPI*);
      void (*unload)();
   } plugins[] = {
      { "ScoreView",     &ScoreViewPluginLoad,     &ScoreViewPluginUnload     },
      { "PinMAME",       &PinMAMEPluginLoad,       &PinMAMEPluginUnload       },
      { "AlphaDMD",      &AlphaDMDPluginLoad,      &AlphaDMDPluginUnload      },
      { "B2S",           &B2SPluginLoad,           &B2SPluginUnload           },
      { "B2SLegacy",     &B2SLegacyPluginLoad,     &B2SLegacyPluginUnload     },
      { "DOF",           &DOFPluginLoad,           &DOFPluginUnload           },
      { "DMDUtil",       &DMDUtilPluginLoad,       &DMDUtilPluginUnload       },
      { "FlexDMD",       &FlexDMDPluginLoad,       &FlexDMDPluginUnload       },
      { "PUP",           &PUPPluginLoad,           &PUPPluginUnload           },
      { "RemoteControl", &RemoteControlPluginLoad, &RemoteControlPluginUnload },
      { "Serum",         &SerumPluginLoad,         &SerumPluginUnload         },
      { "VNI",           &VNIPluginLoad,           &VNIPluginUnload           },
      { "WMP",           &WMPPluginLoad,           &WMPPluginUnload           },
      { "UpscaleDMD",    &UpscaleDMDPluginLoad,    &UpscaleDMDPluginUnload    },
#ifdef HAS_VPMU_PLUGIN
      // Last: loads after PinMAME, so its host-message handlers run after PinMAME's
      { "VPMU",          &VPMUPluginLoad,          &VPMUPluginUnload          },
#endif
   };

   for (size_t i = 0; i < std::size(plugins); ++i) {
      auto& p = plugins[i];
      MsgPI::MsgPluginManager::GetInstance().RegisterPlugin(p.id, p.id, p.id, "", "", "", p.load, p.unload);
   }
}

void VPinballLib::Log(VPINBALL_LOG_LEVEL level, const string& message)
{
   switch (level) {
      case VPINBALL_LOG_LEVEL_DEBUG:
         PLOGD << message;
         break;
      case VPINBALL_LOG_LEVEL_INFO:
         PLOGI << message;
         break;
      case VPINBALL_LOG_LEVEL_WARN:
         PLOGW << message;
         break;
      case VPINBALL_LOG_LEVEL_ERROR:
         PLOGE << message;
         break;
   }
}

void VPinballLib::ResetLog()
{
   Logger::GetInstance()->Truncate();
}

int VPinballLib::LoadValueInt(const string& sectionName, const string& key, int defaultValue)
{
   // Use table settings when a table is loaded, otherwise use global settings
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
   {
      const auto* existingProp = Settings::GetRegistry().GetProperty(existingId.value());
      if (existingProp->m_type == VPX::Properties::PropertyDef::Type::Enum ||
          existingProp->m_type == VPX::Properties::PropertyDef::Type::Int ||
          existingProp->m_type == VPX::Properties::PropertyDef::Type::Bool)
         return settings.GetInt(existingId.value());

      PLOGW << "LoadValueInt: property " << sectionName << '.' << key << " exists but is not int-compatible type";
      return defaultValue;
   }

   const auto propId = Settings::GetRegistry().Register(std::make_unique<VPX::Properties::IntPropertyDef>(sectionName, key, ""s, ""s, true, INT_MIN, INT_MAX, defaultValue));
   return settings.GetInt(propId);
}

void VPinballLib::SaveValueInt(const string& sectionName, const string& key, int value)
{
   // Use table settings when a table is loaded, otherwise use global settings
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;
   const bool asTableOverride = (g_pplayer && g_pplayer->m_ptable);

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
      settings.Set(existingId.value(), value, asTableOverride);
   else
      settings.Set(Settings::GetRegistry().Register(std::make_unique<VPX::Properties::IntPropertyDef>(sectionName, key, ""s, ""s, true, INT_MIN, INT_MAX, value)), value, asTableOverride);
   settings.Save();
}

float VPinballLib::LoadValueFloat(const string& sectionName, const string& key, float defaultValue)
{
   // Use table settings when a table is loaded, otherwise use global settings.
   // Save writes per-table overrides while a player is active, so Load must read
   // through the table settings too or per-table values never round-trip.
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
   {
      const auto* existingProp = Settings::GetRegistry().GetProperty(existingId.value());
      if (existingProp->m_type == VPX::Properties::PropertyDef::Type::Float)
         return settings.GetFloat(existingId.value());

      PLOGW << "LoadValueFloat: property " << sectionName << '.' << key << " exists but is not float type";
      return defaultValue;
   }

   const auto propId = Settings::GetRegistry().Register(std::make_unique<VPX::Properties::FloatPropertyDef>(sectionName, key, ""s, ""s, true, FLT_MIN, FLT_MAX, 0.f, defaultValue));
   return settings.GetFloat(propId);
}

void VPinballLib::SaveValueFloat(const string& sectionName, const string& key, float value)
{
   // Use table settings when a table is loaded, otherwise use global settings
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;
   const bool asTableOverride = (g_pplayer && g_pplayer->m_ptable);

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
      settings.Set(existingId.value(), value, asTableOverride);
   else
      settings.Set(Settings::GetRegistry().Register(std::make_unique<VPX::Properties::FloatPropertyDef>(sectionName, key, ""s, ""s, true, FLT_MIN, FLT_MAX, 0.f, value)), value, asTableOverride);
   settings.Save();
}

string VPinballLib::LoadValueString(const string& sectionName, const string& key, const string& defaultValue)
{
   // Use table settings when a table is loaded, otherwise use global settings (see LoadValueFloat)
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
   {
      const auto* existingProp = Settings::GetRegistry().GetProperty(existingId.value());
      if (existingProp->m_type == VPX::Properties::PropertyDef::Type::String)
         return settings.GetString(existingId.value());

      PLOGW << "LoadValueString: property " << sectionName << '.' << key << " exists but is not string type";
      return defaultValue;
   }

   const auto propId = Settings::GetRegistry().Register(std::make_unique<VPX::Properties::StringPropertyDef>(sectionName, key, ""s, ""s, true, defaultValue));
   return settings.GetString(propId);
}

void VPinballLib::SaveValueString(const string& sectionName, const string& key, const string& value)
{
   // Use table settings when a table is loaded, otherwise use global settings
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;
   const bool asTableOverride = (g_pplayer && g_pplayer->m_ptable);

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
      settings.Set(existingId.value(), value, asTableOverride);
   else
      settings.Set(Settings::GetRegistry().Register(std::make_unique<VPX::Properties::StringPropertyDef>(sectionName, key, ""s, ""s, true, value)), value, asTableOverride);
   settings.Save();
}

bool VPinballLib::LoadValueBool(const string& sectionName, const string& key, bool defaultValue)
{
   // Use table settings when a table is loaded, otherwise use global settings (see LoadValueFloat)
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
   {
      const auto* existingProp = Settings::GetRegistry().GetProperty(existingId.value());
      if (existingProp->m_type == VPX::Properties::PropertyDef::Type::Bool)
         return settings.GetBool(existingId.value());

      PLOGW << "LoadValueBool: property " << sectionName << '.' << key << " exists but is not bool type";
      return defaultValue;
   }

   const auto propId = Settings::GetRegistry().Register(std::make_unique<VPX::Properties::BoolPropertyDef>(sectionName, key, ""s, ""s, true, defaultValue));
   return settings.GetBool(propId);
}

void VPinballLib::SaveValueBool(const string& sectionName, const string& key, bool value)
{
   // Use table settings when a table is loaded, otherwise use global settings
   Settings& settings = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable->m_settings : g_pvp->m_settings;
   const bool asTableOverride = (g_pplayer && g_pplayer->m_ptable);

   if (const auto existingId = Settings::GetRegistry().GetPropertyId(sectionName, key); existingId.has_value())
      settings.Set(existingId.value(), value, asTableOverride);
   else
      settings.Set(Settings::GetRegistry().Register(std::make_unique<VPX::Properties::BoolPropertyDef>(sectionName, key, ""s, ""s, true, value)), value, asTableOverride);
   settings.Save();
}

VPINBALL_STATUS VPinballLib::ResetIni()
{
   string iniFilePath = g_pvp->GetPrefPath() + "VPinballX.ini";
   if (!std::filesystem::remove(iniFilePath))
    return VPINBALL_STATUS_FAILURE;

   g_pvp->m_settings.SetIniPath(iniFilePath);
   g_pvp->m_settings.Load(true);
   g_pvp->m_settings.Save();
   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::ResetTableIni()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return VPINBALL_STATUS_FAILURE;

   // Get the table INI file path and delete it
   const string iniFilePath = g_pplayer->m_ptable->GetSettingsFileName();
   if (!iniFilePath.empty())
      std::filesystem::remove(iniFilePath);

   // Reset in-memory table settings (clears all overrides, falls back to global defaults)
   g_pplayer->m_ptable->m_settings.Reset();
   g_pplayer->m_ptable->m_settings.Load(false);

   // Reset scene lighting back to Table mode (SetEmissionScale forces User mode)
   if (g_pplayer->m_renderer)
   {
      g_pplayer->m_renderer->m_sceneLighting.SetMode(Renderer::SceneLighting::Mode::Table);
      SuspendStaticPrepassForLiveTweak();
      g_pplayer->m_renderer->MarkShaderDirty();
   }

   return VPINBALL_STATUS_SUCCESS;
}

void VPinballLib::UpdateWebServer()
{
   m_webServer.Update();
}

void VPinballLib::RefreshWebServer()
{
   m_webServer.RefreshUrl();
}

VPINBALL_STATUS VPinballLib::LoadTable(const string& tablePath)
{
   PLOGI.printf("LoadTable called with path: %s", tablePath.c_str());

   // Close any existing table before loading a new one
   // This prevents the race condition where a previous table is still active
   CComObject<PinTable>* existingTable = g_pvp->GetActiveTable();
   if (existingTable)
   {
      PLOGI.printf("Closing existing table before loading new one: %s", existingTable->m_filename.c_str());
      g_pvp->CloseTable(existingTable);
   }

   // Reset cancellation flag before starting
   VPXProgress::Reset();

   VPXProgress progress;
   g_pvp->LoadFileName(tablePath, true, &progress);

   // Check if loading was cancelled
   if (progress.IsCancelled())
   {
      PLOGI.printf("Table loading was cancelled");
      return VPINBALL_STATUS_FAILURE;
   }

   // Verify the correct table was loaded (not just any table being active)
   CComObject<PinTable>* loadedTable = g_pvp->GetActiveTable();
   if (!loadedTable)
   {
      PLOGE.printf("Table load failed - no active table");
      return VPINBALL_STATUS_FAILURE;
   }

   // Check that the loaded table matches the requested path
   if (loadedTable->m_filename != tablePath)
   {
      PLOGE.printf("Table load mismatch! Requested: %s, Got: %s", tablePath.c_str(), loadedTable->m_filename.c_str());
      // Close the wrong table
      g_pvp->CloseTable(loadedTable);
      return VPINBALL_STATUS_FAILURE;
   }

   PLOGI.printf("Table loaded successfully: %s", loadedTable->m_filename.c_str());
   return VPINBALL_STATUS_SUCCESS;
}

void VPinballLib::CancelLoading()
{
   PLOGI.printf("CancelLoading called");
   VPXProgress::SetCancelled(true);
}

VPINBALL_STATUS VPinballLib::ExtractTableScript()
{
   CComObject<PinTable>* const pActiveTable = g_pvp->GetActiveTable();
   if (!pActiveTable)
      return VPINBALL_STATUS_FAILURE;

   string tempPath = g_pvp->GetPrefPath() + "temp_script.vbs";
   pActiveTable->m_pcv->SaveToFile(tempPath);

   std::filesystem::path tablePath(pActiveTable->m_filename);
   string vbsFilename = tablePath.stem().string() + ".vbs";

   string destPath = tablePath.parent_path().string() + PATH_SEPARATOR_CHAR + vbsFilename;

   try {
      std::filesystem::copy_file(tempPath, destPath, std::filesystem::copy_options::overwrite_existing);
      std::filesystem::remove(tempPath);
   }
   
   catch (const std::exception& e) {
      PLOGE.printf("Failed to save script file: %s", e.what());
      std::filesystem::remove(tempPath);
      g_pvp->CloseTable(pActiveTable);
      return VPINBALL_STATUS_FAILURE;
   }

   g_pvp->CloseTable(pActiveTable);

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::Play()
{
   if (m_gameLoop)
      return VPINBALL_STATUS_FAILURE;

   CComObject<PinTable>* const pActiveTable = g_pvp->GetActiveTable();
   if (!pActiveTable)
      return VPINBALL_STATUS_FAILURE;

   ResetScoreViewSources();

   return SDL_RunOnMainThread([](void*) { g_pvp->DoPlay(0); }, nullptr, true)
       ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALL_STATUS VPinballLib::Stop()
{
   CComObject<PinTable>* const pActiveTable = g_pvp->GetActiveTable();
   if (!pActiveTable)
      return VPINBALL_STATUS_FAILURE;

   pActiveTable->QuitPlayer(Player::CS_CLOSE_APP);

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::Pause()
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   PLOGI << "Pause: Setting play state to false and suspending render loop";

   // First pause the game logic: done by the game thread, before it acknowledges the suspend below
   m_playStateRequest.Ask(false, &ApplyPlayState);

   // Pause the audio devices so the SDL audio callback thread parks — without this,
   // Samsung's Freecess sees an active audio thread and refuses to freeze the process
   // (result:12), keeping the phone warm and draining battery while user is on menu.
   if (g_pplayer->m_audioPlayer)
      g_pplayer->m_audioPlayer->SetPaused(true);

   // Now suspend the render loop and wait for it to stop
   // This is critical for Android - we must stop rendering BEFORE the surface is destroyed
   m_suspendAcknowledged.store(false);
   m_suspended.store(true);

   // Park the bgfx render thread and BLOCK until it confirms it has stopped presenting. The render
   // thread runs bgfx::frame()/present on its own thread, separate from the game-logic thread that
   // sets m_suspendAcknowledged below, so that ack alone does NOT stop presentation. Without this the
   // render thread runs one more present against the Surface that onPause is destroying, recreating the
   // swapchain against a freed ANativeWindow and crashing in SwapChainVK::update (Family A SIGSEGV).
   if (g_pplayer->m_renderer && g_pplayer->m_renderer->m_renderDevice)
      g_pplayer->m_renderer->m_renderDevice->ParkRenderThread();

   // Wait for the render loop to acknowledge the suspend (with timeout)
   {
      std::unique_lock<std::mutex> lock(m_suspendMutex);
      bool acknowledged = m_suspendCV.wait_for(lock, std::chrono::milliseconds(500), [this]() {
         return m_suspendAcknowledged.load();
      });
      if (acknowledged) {
         PLOGI << "Pause: Render loop acknowledged suspend";
      } else {
         PLOGW << "Pause: Timeout waiting for render loop to suspend (may already be idle)";
      }
   }

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::Resume()
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   PLOGI << "Resume: Clearing suspend and resuming play state";

   // Release the render thread parked in Pause() BEFORE re-enabling frame production, so the park flag
   // is already cleared by the time the game loop posts the first frame and wakes the render thread.
   if (g_pplayer->m_renderer && g_pplayer->m_renderer->m_renderDevice)
      g_pplayer->m_renderer->m_renderDevice->UnparkRenderThread();

   // Clear the suspend flag so the render loop / game loop can run again
   m_suspended.store(false);
   m_suspendAcknowledged.store(false);

   // Unpause audio — matches Pause() above.
   if (g_pplayer->m_audioPlayer)
      g_pplayer->m_audioPlayer->SetPaused(false);

   // Then resume the game logic
   m_playStateRequest.Ask(true, &ApplyPlayState);

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::SoftPause()
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   PLOGI << "SoftPause: Pausing game logic only (rendering continues)";

   // Only pause the game logic - keep rendering so live settings preview works
   m_playStateRequest.Ask(false, &ApplyPlayState);

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::SoftResume()
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   PLOGI << "SoftResume: Resuming game logic";
   m_playStateRequest.Ask(true, &ApplyPlayState);

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::RefreshPlugins()
{
   // Only between tables: a running table's plugins keep what they started with.
   if (g_pplayer)
      return VPINBALL_STATUS_FAILURE;
   VPXPluginAPIImpl::GetInstance().ReloadPluginSettings();
   for (const auto& plugin : MsgPI::MsgPluginManager::GetInstance().GetPlugins()) {
      if (!plugin->IsLoaded() && LoadValueBool("Plugin."s + plugin->m_id, "Enable", false)) {
         PLOGI << "RefreshPlugins: loading " << plugin->m_id;
         plugin->Load(&MsgPI::MsgPluginManager::GetInstance().GetMsgAPI());
      }
   }
   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::PushKeyEvent(int scancode, bool pressed)
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   // Mirrors exactly what SDLInputHandler::HandleSDLEvent does after pulling
   // an SDL_EVENT_KEY_DOWN/UP off the queue (see SDLInputHandler.h:57):
   //   m_pininput.PushButtonEvent(GetKeyboardDeviceId(), scancode, ts, down);
   // Downstream path (InputAction callback → FireDispID → VBS vpmKeyDown) is
   // therefore identical to a real keypress. Skipping SDL's queue and our
   // own m_eventQueue / m_gameLoop gate makes this deterministic — the
   // in-game service-menu overlay needs every tap to land.
   g_pplayer->m_pininput.PushButtonEvent(
      g_pplayer->m_pininput.GetKeyboardDeviceId(),
      static_cast<uint16_t>(scancode),
      SDL_GetTicksNS(),
      pressed);

   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::SetReplayExportSurface(void* nativeWindow, int width, int height)
{
#ifdef __ANDROID__
   PLOGI << "SetReplayExportSurface: " << nativeWindow << " (" << width << 'x' << height << ')';
   ::g_replayExportWidth = width;
   ::g_replayExportHeight = height;
   ::g_replayExportNwh = nativeWindow;
   return VPINBALL_STATUS_SUCCESS;
#else
   return VPINBALL_STATUS_FAILURE;
#endif
}

VPINBALL_STATUS VPinballLib::SetReplayExportFrameCallback(VPinballReplayFrameCallback callback)
{
#if defined(__APPLE__) && TARGET_OS_IOS
   PLOGI << "SetReplayExportFrameCallback: " << (callback ? "set" : "cleared") << " (" << ::g_replayExportFramesDelivered.exchange(0) << " frames delivered)";
   ::g_replayExportFrameSink.store(callback);
   return VPINBALL_STATUS_SUCCESS;
#else
   (void)callback;
   return VPINBALL_STATUS_FAILURE;
#endif
}

VPINBALL_STATUS VPinballLib::SetThermalStatus(int status)
{
   RuntimeStats::SetThermalStatus(status);
   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::SetBatteryTempC(float tempC)
{
   RuntimeStats::SetBatteryTempC(tempC);
   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::SetBloomStrength(float strength)
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return VPINBALL_STATUS_FAILURE;

   g_pplayer->m_ptable->m_bloom_strength = strength;
   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetBloomStrength()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 1.0f;

   return g_pplayer->m_ptable->m_bloom_strength;
}

VPINBALL_STATUS VPinballLib::SetReflectionMode(int mode)
{
   if (!g_pplayer || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   mode = clamp(mode, (int)RenderProbe::REFL_NONE, (int)RenderProbe::REFL_DYNAMIC);
   g_pplayer->m_renderer->SetMaxReflectionMode((RenderProbe::ReflectionMode)mode);
   return VPINBALL_STATUS_SUCCESS;
}

int VPinballLib::GetReflectionMode()
{
   if (!g_pplayer || !g_pplayer->m_renderer)
      return (int)RenderProbe::REFL_STATIC;

   return (int)g_pplayer->m_renderer->GetUserReflectionMode();
}

VPINBALL_STATUS VPinballLib::SetUserCGBrightness(float v)
{
   if (!g_pplayer || !g_pplayer->m_renderer) return VPINBALL_STATUS_FAILURE;
   g_pplayer->m_renderer->SetUserCGBrightness(v);
   return VPINBALL_STATUS_SUCCESS;
}
VPINBALL_STATUS VPinballLib::SetUserCGContrast(float v)
{
   if (!g_pplayer || !g_pplayer->m_renderer) return VPINBALL_STATUS_FAILURE;
   g_pplayer->m_renderer->SetUserCGContrast(v);
   return VPINBALL_STATUS_SUCCESS;
}
VPINBALL_STATUS VPinballLib::SetUserCGSaturation(float v)
{
   if (!g_pplayer || !g_pplayer->m_renderer) return VPINBALL_STATUS_FAILURE;
   g_pplayer->m_renderer->SetUserCGSaturation(v);
   return VPINBALL_STATUS_SUCCESS;
}
VPINBALL_STATUS VPinballLib::SetUserCGTemperature(float v)
{
   if (!g_pplayer || !g_pplayer->m_renderer) return VPINBALL_STATUS_FAILURE;
   g_pplayer->m_renderer->SetUserCGTemperature(v);
   return VPINBALL_STATUS_SUCCESS;
}
float VPinballLib::GetUserCGBrightness()  { return (g_pplayer && g_pplayer->m_renderer) ? g_pplayer->m_renderer->GetUserCGBrightness()  : 1.f; }
float VPinballLib::GetUserCGContrast()    { return (g_pplayer && g_pplayer->m_renderer) ? g_pplayer->m_renderer->GetUserCGContrast()    : 1.f; }
float VPinballLib::GetUserCGSaturation()  { return (g_pplayer && g_pplayer->m_renderer) ? g_pplayer->m_renderer->GetUserCGSaturation()  : 1.f; }
float VPinballLib::GetUserCGTemperature() { return (g_pplayer && g_pplayer->m_renderer) ? g_pplayer->m_renderer->GetUserCGTemperature() : 0.f; }

VPINBALL_STATUS VPinballLib::SetEmissionScale(float scale)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   // Set the scene lighting mode to User and update the light level
   // This mirrors what the in-game UI does for live updates
   g_pplayer->m_renderer->m_sceneLighting.SetMode(Renderer::SceneLighting::Mode::User);
   g_pplayer->m_renderer->m_sceneLighting.SetUserLightLevel(scale);

   // Also update the table's global emission scale for consistency
   g_pplayer->m_ptable->m_globalEmissionScale = scale;

   // Trigger renderer update (same as MiscSettingsPage::RequestDynamicRendererUpdate)
   SuspendStaticPrepassForLiveTweak();
   g_pplayer->m_renderer->MarkShaderDirty();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetEmissionScale()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 1.0f;

   // Return the scene lighting's current emission scale (the actual rendered value)
   if (g_pplayer->m_renderer)
      return g_pplayer->m_renderer->m_sceneLighting.GetGlobalEmissionScale();

   return g_pplayer->m_ptable->m_globalEmissionScale;
}

VPINBALL_STATUS VPinballLib::SetFOV(float fov)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   // Clamp FOV to reasonable range (10-90 degrees)
   fov = clamp(fov, 10.0f, 90.0f);

   // Update the view setup FOV
   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mFOV = fov;

   // Disable static pre-pass for live preview (like the in-game UI does)
   SuspendStaticPrepassForLiveTweak();
   // Trigger renderer update to apply changes live
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetFOV()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 45.0f;  // Default 45 degrees

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return viewSetup.mFOV;
}

VPINBALL_STATUS VPinballLib::SetLookAt(float lookAt)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   // LookAt is a percentage (0-100) - where on table camera looks
   // 0 = bottom (flippers), 100 = top
   lookAt = clamp(lookAt, 0.0f, 100.0f);

   // Update the view setup LookAt
   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mLookAt = lookAt;

   // Disable static pre-pass for live preview (like the in-game UI does)
   SuspendStaticPrepassForLiveTweak();
   // Trigger renderer update to apply changes live
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetLookAt()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 25.0f;  // Default ~25%

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return viewSetup.mLookAt;
}

VPINBALL_STATUS VPinballLib::SetLayback(float layback)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   // Layback is -90 to 90 degrees (fake visual stretch for depth effect)
   layback = clamp(layback, -90.0f, 90.0f);

   // Update the view setup Layback
   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mLayback = layback;

   // Disable static pre-pass for live preview (like the in-game UI does)
   SuspendStaticPrepassForLiveTweak();
   // Trigger renderer update to apply changes live
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetLayback()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 0.0f;  // Default 0 degrees

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return viewSetup.mLayback;
}

VPINBALL_STATUS VPinballLib::SetViewX(float x)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mViewX = CMTOVPU(x);

   SuspendStaticPrepassForLiveTweak();
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetViewX()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 0.0f;

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return VPUTOCM(viewSetup.mViewX);
}

VPINBALL_STATUS VPinballLib::SetViewY(float y)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mViewY = CMTOVPU(y);

   SuspendStaticPrepassForLiveTweak();
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetViewY()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 20.0f;  // Default 20cm

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return VPUTOCM(viewSetup.mViewY);
}

VPINBALL_STATUS VPinballLib::SetViewZ(float z)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mViewZ = CMTOVPU(z);

   SuspendStaticPrepassForLiveTweak();
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetViewZ()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 70.0f;  // Default 70cm

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return VPUTOCM(viewSetup.mViewZ);
}

VPINBALL_STATUS VPinballLib::SetViewScaleX(float scaleX)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   // Same bounds as the ViewDTScaleX/ViewFSSScaleX table-override settings
   scaleX = clamp(scaleX, 0.5f, 1.5f);

   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mSceneScaleX = scaleX;

   SuspendStaticPrepassForLiveTweak();
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetViewScaleX()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 1.0f;

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return viewSetup.mSceneScaleX;
}

VPINBALL_STATUS VPinballLib::SetViewScaleY(float scaleY)
{
   if (!g_pplayer || !g_pplayer->m_ptable || !g_pplayer->m_renderer)
      return VPINBALL_STATUS_FAILURE;

   // Same bounds as the ViewDTScaleY/ViewFSSScaleY table-override settings
   scaleY = clamp(scaleY, 0.5f, 1.5f);

   ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   viewSetup.mSceneScaleY = scaleY;

   SuspendStaticPrepassForLiveTweak();
   g_pplayer->m_renderer->InitLayout();

   return VPINBALL_STATUS_SUCCESS;
}

void VPinballLib::SuspendStaticPrepassForLiveTweak()
{
   if (!g_pplayer || !g_pplayer->m_renderer)
      return;
   if (m_liveTweakPrepassSuspended && m_liveTweakPlayer == g_pplayer)
      return; // already suspended for this player
   // Mirrors the in-game UI: while a settings/camera page is open the scene renders fully dynamic so the change is
   // visible at once. Upstream re-enables the prepass when the page closes; here that is CommitLiveTweaks().
   g_pplayer->m_renderer->DisableStaticPrePass(true);
   m_liveTweakPrepassSuspended = true;
   m_liveTweakPlayer = g_pplayer;
}

VPINBALL_STATUS VPinballLib::CommitLiveTweaks()
{
   if (!m_liveTweakPrepassSuspended)
      return VPINBALL_STATUS_SUCCESS;
   m_liveTweakPrepassSuspended = false;
   if (!g_pplayer || !g_pplayer->m_renderer || m_liveTweakPlayer != g_pplayer)
   {
      m_liveTweakPlayer = nullptr;
      return VPINBALL_STATUS_SUCCESS; // that player is gone, its renderer went with it
   }
   m_liveTweakPlayer = nullptr;
   // Back to +0 on the counter: the static prepass is dirty again and re-renders once, with the committed values, on the
   // next frame (a "Prerendering static parts" pass, so a short stall right after the editing UI closes).
   g_pplayer->m_renderer->DisableStaticPrePass(false);
   return VPINBALL_STATUS_SUCCESS;
}

float VPinballLib::GetViewScaleY()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return 1.0f;

   const ViewSetup& viewSetup = g_pplayer->m_ptable->GetViewSetup();
   return viewSetup.mSceneScaleY;
}

string VPinballLib::GetTableName()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return "";

   return g_pplayer->m_ptable->m_tableName;
}

string VPinballLib::GetTableVersion()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return "";

   return g_pplayer->m_ptable->m_version;
}

VPINBALL_VIEW_MODE VPinballLib::GetViewMode()
{
   // Use player's table if playing, otherwise use editor's table
   PinTable* pTable = (g_pplayer && g_pplayer->m_ptable) ? g_pplayer->m_ptable : (g_pvp ? g_pvp->GetActiveTable() : nullptr);
   if (!pTable)
      return VPINBALL_VIEW_MODE_DESKTOP;

   switch (pTable->GetViewMode())
   {
   case BG_DESKTOP: return VPINBALL_VIEW_MODE_DESKTOP;
   case BG_FSS: return VPINBALL_VIEW_MODE_FSS;
   case BG_FULLSCREEN: return VPINBALL_VIEW_MODE_CABINET;
   default: return VPINBALL_VIEW_MODE_DESKTOP;
   }
}

VPINBALL_STATUS VPinballLib::SetViewMode(VPINBALL_VIEW_MODE mode)
{
   // Must have an active player with a table
   if (!g_pplayer || !g_pplayer->m_ptable)
      return VPINBALL_STATUS_FAILURE;

   ViewSetupID viewMode;
   switch (mode)
   {
   case VPINBALL_VIEW_MODE_DESKTOP: viewMode = BG_DESKTOP; break;
   case VPINBALL_VIEW_MODE_FSS: viewMode = BG_FSS; break;
   case VPINBALL_VIEW_MODE_CABINET: viewMode = BG_FULLSCREEN; break;
   default: return VPINBALL_STATUS_FAILURE;
   }

   // Must run on main thread for renderer operations
   return SDL_RunOnMainThread([](void* userdata) {
      ViewSetupID vm = *static_cast<ViewSetupID*>(userdata);
      // Use player's table - this is what the in-game UI does
      if (g_pplayer && g_pplayer->m_ptable)
      {
         g_pplayer->m_ptable->SetViewSetupOverride(vm);
         if (g_pplayer->m_renderer)
         {
            // Disable static pre-pass, recalculate layout, then re-enable
            g_pplayer->m_renderer->DisableStaticPrePass(true);
            g_pplayer->m_renderer->InitLayout();
            // Re-enable static pre-pass so DT image renders again
            g_pplayer->m_renderer->DisableStaticPrePass(false);
         }
      }
   }, &viewMode, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALL_STATUS VPinballLib::CycleViewMode()
{
   // Must have an active player with a table
   if (!g_pplayer || !g_pplayer->m_ptable)
      return VPINBALL_STATUS_FAILURE;

   // Must run on main thread for renderer operations
   return SDL_RunOnMainThread([](void*) {
      // Use player's table - this is what the in-game UI does
      if (!g_pplayer || !g_pplayer->m_ptable)
         return;

      ViewSetupID current = g_pplayer->m_ptable->GetViewMode();
      ViewSetupID next;
      switch (current)
      {
      case BG_DESKTOP: next = BG_FSS; break;
      case BG_FSS: next = BG_FULLSCREEN; break;
      case BG_FULLSCREEN: next = BG_DESKTOP; break;
      default: next = BG_DESKTOP; break;
      }

      g_pplayer->m_ptable->SetViewSetupOverride(next);
      if (g_pplayer->m_renderer)
      {
         // Disable static pre-pass, recalculate layout, then re-enable
         g_pplayer->m_renderer->DisableStaticPrePass(true);
         g_pplayer->m_renderer->InitLayout();
         // Re-enable static pre-pass so DT image renders again
         g_pplayer->m_renderer->DisableStaticPrePass(false);
      }
   }, nullptr, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALL_STATUS VPinballLib::PlayerResized(int width, int height, int pixelWidth, int pixelHeight)
{
   if (!g_pplayer || width <= 0 || height <= 0 || pixelWidth <= 0 || pixelHeight <= 0)
      return VPINBALL_STATUS_FAILURE;

   int size[] = { width, height, pixelWidth, pixelHeight };

   // The game loop runs on the main thread
   return SDL_RunOnMainThread([](void* userdata) {
      const int* const s = static_cast<int*>(userdata);
      if (g_pplayer)
         g_pplayer->OnWindowResized(s[0], s[1], s[2], s[3]);
   }, size, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALL_STATUS VPinballLib::ToggleScoreView(bool enable, int x, int y, int width, int height)
{
   // Must have an active player with a table
   if (!g_pplayer || !g_pplayer->m_ptable)
      return VPINBALL_STATUS_FAILURE;

   struct ScoreViewParams {
      bool enable;
      int x, y, width, height;
   };
   ScoreViewParams params = { enable, x, y, width, height };

   // Must run on main thread for renderer operations
   return SDL_RunOnMainThread([](void* userdata) {
      ScoreViewParams* p = static_cast<ScoreViewParams*>(userdata);
      if (!g_pplayer || !g_pplayer->m_ptable)
         return;

      if (p->enable)
      {
         // Enable ScoreView in embedded mode
         g_pplayer->m_scoreViewOutput.SetMode(g_pplayer->m_ptable->m_settings, VPX::RenderOutput::OM_EMBEDDED);
         g_pplayer->m_scoreViewOutput.SetPos(p->x, p->y);
         g_pplayer->m_scoreViewOutput.SetWidth(p->width);
         g_pplayer->m_scoreViewOutput.SetHeight(p->height);
      }
      else
      {
         // Disable ScoreView
         g_pplayer->m_scoreViewOutput.SetMode(g_pplayer->m_ptable->m_settings, VPX::RenderOutput::OM_DISABLED);
      }
   }, &params, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALL_STATUS VPinballLib::GetScoreViewSourceSize(int& width, int& height)
{
   // The shape of what drew into the ScoreView last frame (see ResolveScoreViewSourceSize).
   ResolveScoreViewSourceSize(width, height);
   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::GetScoreViewScoreSize(int& width, int& height)
{
   std::lock_guard<std::mutex> lock(g_scorePanelMutex);
   const ScorePanel::Size score = g_scorePanel.IsCombined() ? g_scorePanel.GetScore() : ScorePanel::Size {};
   width = score.w;
   height = score.h;
   return VPINBALL_STATUS_SUCCESS;
}

VPINBALL_STATUS VPinballLib::CaptureScoreView()
{
   if (!g_pplayer || !g_pplayer->m_ptable)
      return VPINBALL_STATUS_FAILURE;

   // Read the live, user-chosen ScoreView placement and crop the framebuffer
   // there. Do NOT move/resize the ScoreView — the host app has placed it via
   // VPinballToggleScoreView at the user's selected size+position; touching it
   // would race with the renderer (the screenshot can fire before SetPos/Size
   // takes effect, producing a misaligned crop — playfield slices, or the
   // left-edge-of-DMD slice the user reported).
   return SDL_RunOnMainThread([](void* userdata) {
      auto* self = static_cast<VPinballLib*>(userdata);
      if (!g_pplayer || !g_pplayer->m_renderer || !g_pplayer->m_renderer->m_renderDevice)
         return;

      auto& output = g_pplayer->m_scoreViewOutput;
      if (output.GetMode() != VPX::RenderOutput::OM_EMBEDDED) {
         PLOGE << "[DMDCapture] ScoreView is not embedded — capture skipped";
         return;
      }
      VPX::EmbeddedWindow* embedWnd = output.GetEmbeddedWindow();
      if (!embedWnd) {
         PLOGE << "[DMDCapture] ScoreView has no embedded window — capture skipped";
         return;
      }

      // Where the panel is drawn, worked out as Renderer::SetupAncillaryRenderTarget does
      // it, in the pixels of the render target it is drawn into (the backbuffer texture,
      // m_renderWidth x AAfactor): the window's box times the display's pixel density (1
      // on Android, where the host passes pixels; the screen scale on iOS, where it passes
      // points), and x again from the saved side against that target's real width, but for
      // a versus match, where the host's x stands.
      VPX::Window* containerWnd = g_pplayer->m_renderer->m_renderDevice->m_outputWnd[0];
      RenderTarget* const bb = g_pplayer->m_renderer->GetBackBufferTexture();
      const int bbW = bb ? bb->GetWidth() : containerWnd->GetPixelWidth();
      const int bbH = bb ? bb->GetHeight() : containerWnd->GetPixelHeight();
      if (containerWnd->GetWidth() <= 0 || containerWnd->GetHeight() <= 0) {
         PLOGE << "[DMDCapture] the window has no size — capture skipped";
         return;
      }
      const float displayScaleX = static_cast<float>(containerWnd->GetPixelWidth()) / static_cast<float>(containerWnd->GetWidth());
      const float displayScaleY = static_cast<float>(containerWnd->GetPixelHeight()) / static_cast<float>(containerWnd->GetHeight());

      int wndX = 0, wndY = 0;
      embedWnd->GetPos(wndX, wndY);
      const int panelW = static_cast<int>(static_cast<float>(embedWnd->GetWidth()) * displayScaleX);
      int panelH = static_cast<int>(static_cast<float>(embedWnd->GetHeight()) * displayScaleY);
      int panelY = static_cast<int>(static_cast<float>(wndY) * displayScaleY);
      // This picture is the score strip of the app's menus and of score submissions: leave
      // out the PUP video drawn above the score.
      const int videoH = static_cast<int>(std::lround(static_cast<float>(panelH) * GetScorePanelVideoShare()));
      panelY += videoH;
      panelH -= videoH;
      int svPos = 1; // 0 = left, 1 = centre, 2 = right
      if (const auto pid = Settings::GetRegistry().GetPropertyId("Android", "ScoreViewPosition"); pid.has_value())
         svPos = g_pplayer->m_ptable->m_settings.GetInt(pid.value());
      constexpr int pad = 20;
      const int panelX = g_versus ? static_cast<int>(static_cast<float>(wndX) * displayScaleX)
         : svPos == 0 ? pad : svPos == 2 ? bbW - panelW - pad : (bbW - panelW) / 2;

      // The screenshot is the FINAL output, after the upscaler, which is not always the
      // backbuffer's size: the crop is scaled to the screenshot's own size when it
      // arrives (DeliverScoreViewCapture).
      PLOGI << "[DMDCapture] panel " << panelX << "," << panelY << " " << panelW << "x" << panelH
            << " in backbuffer " << bbW << "x" << bbH << " (window " << wndX << "," << wndY << " "
            << embedWnd->GetWidth() << "x" << embedWnd->GetHeight() << ", display scale " << displayScaleX << ")";

      {
         std::lock_guard<std::mutex> lock(self->m_scoreViewCapture.mutex);
         self->m_scoreViewCapture.cropX = panelX;
         self->m_scoreViewCapture.cropY = panelY;
         self->m_scoreViewCapture.cropW = panelW;
         self->m_scoreViewCapture.cropH = panelH;
         self->m_scoreViewCapture.sourceW = bbW;
         self->m_scoreViewCapture.sourceH = bbH;
         self->m_scoreViewCapture.ready = false;
         // We didn't change anything — nothing to restore.
         self->m_scoreViewCapture.needsRestore = false;
      }

      g_pplayer->m_renderer->m_renderDevice->CaptureScreenshot("__scoreview_capture__",
         [](bool success) {
            if (!success) {
               PLOGE << "[DMDCapture] screenshot request failed";
            }
         });
   }, this, true) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

VPINBALL_STATUS VPinballLib::GetScoreViewCapture(int& width, int& height, uint32_t* pixels, int maxPixels)
{
   if (!m_scoreViewCapture.ready)
      return VPINBALL_STATUS_FAILURE;

   std::lock_guard<std::mutex> lock(m_scoreViewCapture.mutex);
   width = m_scoreViewCapture.capturedWidth;
   height = m_scoreViewCapture.capturedHeight;
   const int totalPixels = width * height;
   if (totalPixels > maxPixels || totalPixels <= 0)
      return VPINBALL_STATUS_FAILURE;

   memcpy(pixels, m_scoreViewCapture.pixels.data(), totalPixels * sizeof(uint32_t));
   m_scoreViewCapture.ready = false;
   return VPINBALL_STATUS_SUCCESS;
}

bool VPinballLib::IsScoreViewCapture(const char* filePath) const
{
   return filePath && strcmp(filePath, "__scoreview_capture__") == 0;
}

void VPinballLib::DeliverScoreViewCapture(const uint32_t* framePixels, uint32_t frameWidth, uint32_t frameHeight, bool yflip, bool swapRB)
{
   std::lock_guard<std::mutex> lock(m_scoreViewCapture.mutex);

   // From backbuffer-texture pixels to the screenshot's.
   const int sourceW = m_scoreViewCapture.sourceW;
   const int sourceH = m_scoreViewCapture.sourceH;
   const float scaleX = sourceW > 0 ? static_cast<float>(frameWidth) / static_cast<float>(sourceW) : 1.f;
   const float scaleY = sourceH > 0 ? static_cast<float>(frameHeight) / static_cast<float>(sourceH) : 1.f;
   const int origCropX = static_cast<int>(static_cast<float>(m_scoreViewCapture.cropX) * scaleX);
   const int origCropY = static_cast<int>(static_cast<float>(m_scoreViewCapture.cropY) * scaleY);
   const int origCropW = static_cast<int>(static_cast<float>(m_scoreViewCapture.cropW) * scaleX);
   const int origCropH = static_cast<int>(static_cast<float>(m_scoreViewCapture.cropH) * scaleY);

   int cx = origCropX;
   int cy = origCropY;
   int cw = origCropW;
   int ch = origCropH;

   // Clamp crop rect to frame bounds
   if (cx < 0) cx = 0;
   if (cy < 0) cy = 0;
   if (cw > (int)frameWidth - cx) cw = (int)frameWidth - cx; // cx + cw can be more than an int holds
   if (ch > (int)frameHeight - cy) ch = (int)frameHeight - cy;

   if (cw <= 0 || ch <= 0)
   {
      m_scoreViewCapture.ready = false;
      PLOGE.printf("[DMDCapture] deliver: clamped crop has zero/negative size — capture rejected");
      return;
   }

   PLOGI << "[DMDCapture] frame " << frameWidth << "x" << frameHeight << " -> crop " << cx << "," << cy << " " << cw << "x" << ch;
   m_scoreViewCapture.capturedWidth = cw;
   m_scoreViewCapture.capturedHeight = ch;
   m_scoreViewCapture.pixels.resize(cw * ch);

   for (int row = 0; row < ch; row++)
   {
      // Handle Y-flip: if yflip, row 0 in crop maps to bottom of frame
      int srcRow = yflip ? ((int)frameHeight - 1 - (cy + row)) : (cy + row);
      const uint32_t* srcLine = framePixels + srcRow * frameWidth + cx;
      uint32_t* dstLine = m_scoreViewCapture.pixels.data() + row * cw;

      if (swapRB)
      {
         // Swap R and B channels (Metal BGRA → RGBA)
         for (int col = 0; col < cw; col++)
         {
            uint32_t p = srcLine[col];
            uint8_t b = (p >> 0) & 0xFF;
            uint8_t g = (p >> 8) & 0xFF;
            uint8_t r = (p >> 16) & 0xFF;
            uint8_t a = (p >> 24) & 0xFF;
            dstLine[col] = (a << 24) | (b << 16) | (g << 8) | r;
         }
      }
      else
      {
         memcpy(dstLine, srcLine, cw * sizeof(uint32_t));
      }
   }

   m_scoreViewCapture.ready = true;

   // Restore ScoreView to its original state after capture.
   // IMPORTANT: needsRestore is cleared on the main thread (inside the restore callback),
   // NOT here on the render thread. This prevents a race where CaptureScoreView sees
   // needsRestore=false but the ScoreView hasn't actually been restored yet.
   if (m_scoreViewCapture.needsRestore)
   {
      struct RestoreParams {
         VPinballLib* lib;
         bool disabled;
         int x, y, w, h;
      };
      auto* rp = new RestoreParams{
         this,
         m_scoreViewCapture.wasDisabled,
         m_scoreViewCapture.restoreX, m_scoreViewCapture.restoreY,
         m_scoreViewCapture.restoreW, m_scoreViewCapture.restoreH
      };
      SDL_RunOnMainThread([](void* userdata) {
         auto* rp = static_cast<RestoreParams*>(userdata);
         if (g_pplayer && g_pplayer->m_ptable) {
            if (rp->disabled) {
               g_pplayer->m_scoreViewOutput.SetMode(g_pplayer->m_ptable->m_settings, VPX::RenderOutput::OM_DISABLED);
            } else {
               g_pplayer->m_scoreViewOutput.SetPos(rp->x, rp->y);
               g_pplayer->m_scoreViewOutput.SetWidth(rp->w);
               g_pplayer->m_scoreViewOutput.SetHeight(rp->h);
            }
         }
         // Clear needsRestore AFTER the restore is applied, so CaptureScoreView
         // won't start a new capture while the ScoreView is still in capture state
         {
            std::lock_guard<std::mutex> lock(rp->lib->m_scoreViewCapture.mutex);
            rp->lib->m_scoreViewCapture.needsRestore = false;
         }
         delete rp;
      }, rp, false);  // Don't wait — we're on the render thread
   }
}

VPINBALL_STATUS VPinballLib::ResetTable()
{
   if (!g_pplayer)
      return VPINBALL_STATUS_FAILURE;

   // Must run on the SDL main thread: SetDirectState fires Table_KeyDown synchronously
   // on the calling thread, and the script's reset handling restarts PinMAME. Running it
   // here on the JNI thread races script timers on the game loop (crash in core_setSw).
   bool actionFired = false;
   bool dispatched = SDL_RunOnMainThread([](void* userdata) {
      bool* ok = static_cast<bool*>(userdata);
      *ok = false;
      if (!g_pplayer)
         return;

      // Trigger the Reset action by simulating a key press
      // This is the same action that would be triggered by pressing F3 or the mapped reset key
      auto& inputActions = g_pplayer->m_pininput.GetInputActions();
      unsigned int resetActionId = g_pplayer->m_pininput.GetResetActionId();

      if (resetActionId >= inputActions.size())
         return;

      // Create a direct state slot and trigger press/release
      int slot = inputActions[resetActionId]->NewDirectStateSlot();
      inputActions[resetActionId]->SetDirectState(slot, true);
      inputActions[resetActionId]->SetDirectState(slot, false);

      PLOGI.printf("ResetTable: Reset action triggered");
      *ok = true;
   }, &actionFired, true);

   return (dispatched && actionFired) ? VPINBALL_STATUS_SUCCESS : VPINBALL_STATUS_FAILURE;
}

}
