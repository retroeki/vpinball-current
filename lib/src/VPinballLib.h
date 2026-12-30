// license:GPLv3+

#pragma once

#include <string>
#include <functional>
#include <queue>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include "PlayStateRequest.h"
#include "../include/vpinball/VPinballLib_C.h"
#include "WebServer.h"
#include "core/vpversion.h"

namespace VPinballLib {

using std::string;
using std::vector;

struct ProgressData {
   int progress;
};

struct RumbleData {
   uint16_t lowFrequencyRumble;
   uint16_t highFrequencyRumble;
   uint32_t durationMs;
};

struct ScriptErrorData {
   VPINBALL_SCRIPT_ERROR_TYPE error;
   int line;
   int position;
   string description;
};

struct WebServerData {
   string url;
};

struct WebUploadData {
   string folder;       // path relative to web-root, e.g. "tables" or "" for root
   string file;         // bare filename, e.g. "AFM_v1.vpx"
   uint64_t bytesWritten; // cumulative bytes received so far
   uint64_t totalBytes;   // total file size advertised by client (?length=...)
};

struct GameWaitData {
   int state;           // 1 waiting, 0 over, -1 the game does not run
   string text;         // why it does not
};

struct CommandData {
   string command;
   string data;
};

class VPinballLib
{
public:
   static VPinballLib& Instance()
   {
      static VPinballLib inst;
      return inst;
   }

   int AppInit(int argc, char** argv);
   void AppIterate();
   void AppEvent(SDL_Event* event);
   bool PollAppEvent(SDL_Event& event);
   SDL_Window* GetWindow() { return m_pWindow; }
#ifdef __APPLE__
   void* GetMetalLayer() { return m_pMetalLayer; }
   void SetMetalLayer(void* layer) { m_pMetalLayer = layer; }
#endif
   string GetVersionStringFull() { return VP_VERSION_STRING_FULL_LITERAL; };
   void Init(VPinballEventCallback callback);
   void InitHeadless(VPinballEventCallback callback);  // Init without SDL main thread
   void UpdateEventCallback(VPinballEventCallback callback);  // Update callback without reinit
   void Shutdown();  // Clean up all state for fresh reinit
   bool IsInitialized() const { return m_initialized; }
   static void SendEvent(VPINBALL_EVENT event, void* data);
   void Log(VPINBALL_LOG_LEVEL level, const string& message);
   void ResetLog();
   int LoadValueInt(const string& sectionName, const string& key, int defaultValue);
   void SaveValueInt(const string& sectionName, const string& key, int value);
   float LoadValueFloat(const string& sectionName, const string& key, float defaultValue);
   void SaveValueFloat(const string& sectionName, const string& key, float value);
   string LoadValueString(const string& sectionName, const string& key, const string& defaultValue);
   void SaveValueString(const string& sectionName, const string& key, const string& value);
   bool LoadValueBool(const string& sectionName, const string& key, bool defaultValue);
   void SaveValueBool(const string& sectionName, const string& key, bool value);
   VPINBALL_STATUS ResetIni();
   VPINBALL_STATUS ResetTableIni();
   void UpdateWebServer();
   void RefreshWebServer();
   VPINBALL_STATUS LoadTable(const string& tablePath);
   void CancelLoading();
   VPINBALL_STATUS ExtractTableScript();
   VPINBALL_STATUS Play();
   VPINBALL_STATUS Stop();
   VPINBALL_STATUS Pause();
   VPINBALL_STATUS Resume();
   VPINBALL_STATUS SoftPause();   // Pause game logic only, keep rendering for live settings preview
   VPINBALL_STATUS SoftResume();
   VPINBALL_STATUS RefreshPlugins();
   // Direct-path key event injection. Used by the Android in-game service-menu
   // overlay: the synthetic-key round-trip through SDL's event queue + our own
   // m_eventQueue + the game-loop pump is lossy under load (observed as "some
   // service taps register, some don't" on Data East DMD ROMs), and this
   // bypasses all of it by calling InputManager::PushButtonEvent directly —
   // exactly what SDLInputHandler does for a real keypress.
   // scancode is SDL_Scancode (SDL_SCANCODE_7 = 36, _8 = 37, _END = 77, etc.)
   VPINBALL_STATUS PushKeyEvent(int scancode, bool pressed);
   // Replay export target. nativeWindow is an ANativeWindow* obtained by the
   // JNI layer from a MediaCodec input Surface (or null to clear). Must be set
   // before LoadTable of the export playback session; the render loop then
   // points the bgfx swapchain at it and sizes the backbuffer to width x height.
   // The caller owns the window reference and releases it after clearing.
   VPINBALL_STATUS SetReplayExportSurface(void* nativeWindow, int width, int height);
   VPINBALL_STATUS SetReplayExportFrameCallback(VPinballReplayFrameCallback callback);
   // Called from the Android PowerManager.OnThermalStatusChangedListener so the stats overlay can surface the current thermal state.
   VPINBALL_STATUS SetThermalStatus(int status);
   // Called from Android's ACTION_BATTERY_CHANGED receiver (EXTRA_TEMPERATURE / 10).
   VPINBALL_STATUS SetBatteryTempC(float tempC);
   VPINBALL_STATUS SetBloomStrength(float strength);
   float GetBloomStrength();
   // Playfield reflection quality cap (RenderProbe::ReflectionMode, 0=Off .. 5=Dynamic).
   // Applies live; the in-session value is not re-read from settings, so callers
   // persist it themselves (the Android app stores it per-table as Android.ReflectionMode).
   VPINBALL_STATUS SetReflectionMode(int mode);
   int GetReflectionMode();
   // User color grade — 4 analytic dials baked into a runtime LUT inside Renderer.
   // Defaults: brightness=1.0, contrast=1.0, saturation=1.0, temperature=0.0.
   VPINBALL_STATUS SetUserCGBrightness(float v);
   VPINBALL_STATUS SetUserCGContrast(float v);
   VPINBALL_STATUS SetUserCGSaturation(float v);
   VPINBALL_STATUS SetUserCGTemperature(float v);
   float GetUserCGBrightness();
   float GetUserCGContrast();
   float GetUserCGSaturation();
   float GetUserCGTemperature();
   VPINBALL_STATUS SetEmissionScale(float scale);
   float GetEmissionScale();
   VPINBALL_STATUS SetFOV(float fov);
   float GetFOV();
   VPINBALL_STATUS SetLookAt(float lookAt);
   float GetLookAt();
   VPINBALL_STATUS SetLayback(float layback);
   float GetLayback();
   VPINBALL_STATUS SetViewX(float x);   // Camera X position in cm
   float GetViewX();
   VPINBALL_STATUS SetViewY(float y);   // Camera Y position in cm
   float GetViewY();
   VPINBALL_STATUS SetViewZ(float z);   // Camera Z position in cm
   float GetViewZ();
   VPINBALL_STATUS SetViewScaleX(float scaleX);   // Scene scale along playfield width axis (0.5-1.5)
   float GetViewScaleX();
   VPINBALL_STATUS SetViewScaleY(float scaleY);   // Scene scale along playfield depth axis (0.5-1.5)
   float GetViewScaleY();
   // Live tweak session end. The camera / lighting setters above switch the renderer to fully dynamic rendering
   // (static prepass suspended) so every change shows immediately; call this when the editing UI closes to
   // re-enable the static prepass, which then re-renders once with the final values. No-op when nothing was tweaked.
   VPINBALL_STATUS CommitLiveTweaks();
   string GetTableName();
   string GetTableVersion();
   VPINBALL_VIEW_MODE GetViewMode();
   VPINBALL_STATUS SetViewMode(VPINBALL_VIEW_MODE mode);
   VPINBALL_STATUS CycleViewMode();
   VPINBALL_STATUS PlayerResized(int width, int height, int pixelWidth, int pixelHeight);
   VPINBALL_STATUS ToggleScoreView(bool enable, int x, int y, int width, int height);
   VPINBALL_STATUS GetScoreViewSourceSize(int& width, int& height);
   VPINBALL_STATUS GetScoreViewScoreSize(int& width, int& height);
   VPINBALL_STATUS CaptureScoreView();
   VPINBALL_STATUS GetScoreViewCapture(int& width, int& height, uint32_t* pixels, int maxPixels);

   // Called by screenShot() callback to check if this is a ScoreView capture request
   bool IsScoreViewCapture(const char* filePath) const;
   // Called by screenShot() callback to deliver cropped ScoreView pixels
   void DeliverScoreViewCapture(const uint32_t* framePixels, uint32_t frameWidth, uint32_t frameHeight, bool yflip, bool swapRB);

   VPINBALL_STATUS ResetTable();
   void SetGameLoop(std::function<void()> gameLoop) { m_gameLoop = gameLoop; }

private:
   VPinballLib();
   ~VPinballLib();
   VPinballLib(const VPinballLib&) = delete;
   VPinballLib& operator=(const VPinballLib&) = delete;
   void SetEventCallback(VPinballEventCallback callback);
   static void RegisterStaticPlugins();

   // Static prepass suspension shared by the live camera / lighting setters (see CommitLiveTweaks). Balanced +1/-1 on the
   // renderer's DisableStaticPrePass counter, at most once per player; the player pointer guards against a stale flag
   // after a table change.
   void SuspendStaticPrepassForLiveTweak();
   bool m_liveTweakPrepassSuspended = false;
   const void* m_liveTweakPlayer = nullptr;

   SDL_Window* m_pWindow = nullptr;
#ifdef __APPLE__
   void* m_pMetalLayer = nullptr;
#endif
   WebServer m_webServer;
   std::function<void*(VPINBALL_EVENT, void*)> m_eventCallback = nullptr;
   std::function<void()> m_gameLoop = nullptr;
   std::queue<SDL_Event> m_eventQueue;
   std::mutex m_eventMutex;
   bool m_captureInProgress = false;
   bool m_initialized = false;

   // ScoreView capture state
   struct {
      std::atomic<bool> requested{false};
      std::atomic<bool> ready{false};
      // The ScoreView's rect in backbuffer-texture pixels, and that backbuffer's size: the
      // screenshot is scaled from it when it arrives (DeliverScoreViewCapture).
      int cropX = 0, cropY = 0, cropW = 0, cropH = 0;
      int sourceW = 0, sourceH = 0;
      std::vector<uint32_t> pixels;
      int capturedWidth = 0, capturedHeight = 0;
      std::mutex mutex;
      // State restoration after capture (ScoreView is temporarily resized for quality)
      bool needsRestore = false;
      bool wasDisabled = false;
      int restoreX = 0, restoreY = 0, restoreW = 0, restoreH = 0;
   } m_scoreViewCapture;

   PlayStateRequest m_playStateRequest;
   static void ApplyPlayState(bool play);

   // Suspend/resume synchronization for safe surface lifecycle handling
   std::atomic<bool> m_suspended{false};           // Request to suspend rendering
   std::atomic<bool> m_suspendAcknowledged{false}; // Render loop has acknowledged suspend
   std::mutex m_suspendMutex;
   std::condition_variable m_suspendCV;
};

}
