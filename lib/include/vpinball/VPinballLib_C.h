// license:GPLv3+

#pragma once

// Plain C as well as C++, so Swift can import it through a bridging header (iOS host app).
#ifdef __cplusplus
#define VPINBALL_EXTERN_C extern "C"
#else
#include <stdbool.h>
#include <stdint.h>
#define VPINBALL_EXTERN_C extern
#endif

#ifdef _MSC_VER
#define VPINBALLAPI VPINBALL_EXTERN_C __declspec(dllexport)
#define VPINBALLCALLBACK __stdcall
#else
#define VPINBALLAPI VPINBALL_EXTERN_C __attribute__((visibility("default")))
#define VPINBALLCALLBACK
#endif

// Enums

typedef enum {
   VPINBALL_LOG_LEVEL_DEBUG,
   VPINBALL_LOG_LEVEL_INFO,
   VPINBALL_LOG_LEVEL_WARN,
   VPINBALL_LOG_LEVEL_ERROR
} VPINBALL_LOG_LEVEL;

typedef enum {
   VPINBALL_STATUS_SUCCESS,
   VPINBALL_STATUS_FAILURE
} VPINBALL_STATUS;

typedef enum {
   VPINBALL_SCRIPT_ERROR_TYPE_COMPILE,
   VPINBALL_SCRIPT_ERROR_TYPE_RUNTIME
} VPINBALL_SCRIPT_ERROR_TYPE;

typedef enum {
   VPINBALL_VIEW_MODE_DESKTOP = 0,
   VPINBALL_VIEW_MODE_FSS = 1,
   VPINBALL_VIEW_MODE_CABINET = 2
} VPINBALL_VIEW_MODE;

typedef enum {
   VPINBALL_EVENT_LOADING_ITEMS,
   VPINBALL_EVENT_LOADING_SOUNDS,
   VPINBALL_EVENT_LOADING_IMAGES,
   VPINBALL_EVENT_LOADING_FONTS,
   VPINBALL_EVENT_LOADING_COLLECTIONS,
   VPINBALL_EVENT_PRERENDERING,
   VPINBALL_EVENT_PLAYER_STARTED,
   VPINBALL_EVENT_RUMBLE,
   VPINBALL_EVENT_SCRIPT_ERROR,
   VPINBALL_EVENT_PLAYER_CLOSED,
   VPINBALL_EVENT_WEB_SERVER,
   VPINBALL_EVENT_COMMAND,
   VPINBALL_EVENT_MENU_PRESSED,
   VPINBALL_EVENT_FATAL_ERROR, // Unrecoverable error (GPU/shader/crash) - player will close after this
   // Per-chunk web-server upload progress. Fires once per /upload POST so
   // hosts can render an in-flight indicator on the matching library row.
   VPINBALL_EVENT_WEB_UPLOAD,
   // The source size of what draws into the ScoreView (the ScoreView plugin's layout, a
   // PuP DMD screen's video or a B2S DMD) changed to a new non-zero value. No payload:
   // hosts re-query VPinballGetScoreViewSourceSize and re-fit the embedded DMD box,
   // instead of trusting a one-shot probe at table start.
   VPINBALL_EVENT_SCOREVIEW_SOURCE_SIZE,
   // The table's start waits for its game, a program of its own that takes a while to load.
   // state: 1 waiting (sent about once a second), 0 the wait is over, -1 the game does not run (text: why).
   VPINBALL_EVENT_GAME_WAIT
} VPINBALL_EVENT;

// Callbacks

typedef void (*VPinballEventCallback)(VPINBALL_EVENT, const char*);

// Functions

VPINBALLAPI const char* VPinballGetVersionStringFull();
VPINBALLAPI void VPinballInit(VPinballEventCallback callback);
VPINBALLAPI void VPinballInitHeadless(VPinballEventCallback callback);  // Init without SDL main thread (for services)
VPINBALLAPI void VPinballUpdateEventCallback(VPinballEventCallback callback);  // Update callback without reinit
VPINBALLAPI void VPinballShutdown();  // Clean up all state for fresh reinit
VPINBALLAPI int VPinballIsInitialized();  // Check if already initialized
VPINBALLAPI void VPinballLog(VPINBALL_LOG_LEVEL level, const char* message);
VPINBALLAPI void VPinballResetLog();

// Settings

VPINBALLAPI int VPinballLoadValueInt(const char* pSectionName, const char* pKey, int defaultValue);
VPINBALLAPI void VPinballSaveValueInt(const char* pSectionName, const char* pKey, int value);
VPINBALLAPI float VPinballLoadValueFloat(const char* pSectionName, const char* pKey, float defaultValue);
VPINBALLAPI void VPinballSaveValueFloat(const char* pSectionName, const char* pKey, float value);
VPINBALLAPI const char* VPinballLoadValueString(const char* pSectionName, const char* pKey, const char* pDefaultValue);
VPINBALLAPI void VPinballSaveValueString(const char* pSectionName, const char* pKey, const char* pValue);
VPINBALLAPI int VPinballLoadValueBool(const char* pSectionName, const char* pKey, int defaultValue);
VPINBALLAPI void VPinballSaveValueBool(const char* pSectionName, const char* pKey, int value);
VPINBALLAPI VPINBALL_STATUS VPinballResetIni();
VPINBALLAPI VPINBALL_STATUS VPinballResetTableIni();

// Paths (defined in VPinballLib.cpp). Set before VPinballInit, as the Android host does.
// Internal: the host's private folder with the bundled assets/, scripts/ and plugins/;
// also where VPinballX.ini, vpinball.log and user/ go. Web library / advanced: the two roots
// the web server's file browser can show (the user's library, and the internal folder).

VPINBALLAPI void VPinballSetInternalPath(const char* path);
VPINBALLAPI void VPinballSetWebLibraryPath(const char* path);
VPINBALLAPI void VPinballSetWebAdvancedPath(const char* path);

// Web Server

VPINBALLAPI void VPinballUpdateWebServer();
VPINBALLAPI void VPinballRefreshWebServer();

// Player

VPINBALLAPI VPINBALL_STATUS VPinballLoadTable(const char* pPath);
VPINBALLAPI void VPinballCancelLoading();
VPINBALLAPI VPINBALL_STATUS VPinballExtractTableScript();
VPINBALLAPI VPINBALL_STATUS VPinballPlay();
VPINBALLAPI VPINBALL_STATUS VPinballStop();
VPINBALLAPI VPINBALL_STATUS VPinballPause();
VPINBALLAPI VPINBALL_STATUS VPinballResume();
VPINBALLAPI VPINBALL_STATUS VPinballSoftPause();   // Pause game logic only, keep rendering
VPINBALLAPI VPINBALL_STATUS VPinballSoftResume();
VPINBALLAPI VPINBALL_STATUS VPinballRefreshPlugins(); // Between tables: plugins re-read their settings; enabled ones load
// Direct-path key event injection — bypasses SDL's event queue so every call
// lands deterministically. scancode is an SDL_Scancode value (e.g. 36 for '7',
// 77 for End). pressed: non-zero = key down, zero = key up.
VPINBALLAPI VPINBALL_STATUS VPinballPushKeyEvent(int scancode, int pressed);
// Replay export target: nativeWindow is an ANativeWindow* (from a MediaCodec
// input Surface), or null to clear. Set before loading the export playback
// session; the renderer then targets it at width x height. Android only.
VPINBALLAPI VPINBALL_STATUS VPinballSetReplayExportSurface(void* nativeWindow, int width, int height);
// Replay export frames (iOS): while a sink is set, every frame the player
// presents is read back and handed to it on the render thread, as BGRA pixels
// (width x height, stride bytes per row, top row first), before the next frame
// is submitted, so a slow sink paces the render. The pixels are only valid
// during the call. Set before loading the export playback session; null clears.
// iOS only (Android renders into VPinballSetReplayExportSurface's window).
typedef void (*VPinballReplayFrameCallback)(const void* pixels, int width, int height, int stride);
VPINBALLAPI VPINBALL_STATUS VPinballSetReplayExportFrameCallback(VPinballReplayFrameCallback callback);
VPINBALLAPI VPINBALL_STATUS VPinballSetThermalStatus(int status);
VPINBALLAPI VPINBALL_STATUS VPinballSetBatteryTempC(float tempC);
VPINBALLAPI VPINBALL_STATUS VPinballSetBloomStrength(float strength);
VPINBALLAPI float VPinballGetBloomStrength();
// Playfield reflection quality (0=Off, 1=Balls Only, 2=Static, 3=Static & Balls,
// 4=Static & Unsynced Dynamic, 5=Dynamic). Applies live to the running player.
VPINBALLAPI VPINBALL_STATUS VPinballSetReflectionMode(int mode);
VPINBALLAPI int VPinballGetReflectionMode();
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGBrightness(float v);
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGContrast(float v);
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGSaturation(float v);
VPINBALLAPI VPINBALL_STATUS VPinballSetUserCGTemperature(float v);
VPINBALLAPI float VPinballGetUserCGBrightness();
VPINBALLAPI float VPinballGetUserCGContrast();
VPINBALLAPI float VPinballGetUserCGSaturation();
VPINBALLAPI float VPinballGetUserCGTemperature();
VPINBALLAPI VPINBALL_STATUS VPinballSetEmissionScale(float scale);
VPINBALLAPI float VPinballGetEmissionScale();
VPINBALLAPI VPINBALL_STATUS VPinballSetFOV(float fov);  // Field of View (10-90 degrees, default 45)
VPINBALLAPI float VPinballGetFOV();
VPINBALLAPI VPINBALL_STATUS VPinballSetLookAt(float lookAt);  // Where camera looks on table (0-100%, 0=flippers, 100=top)
VPINBALLAPI float VPinballGetLookAt();
VPINBALLAPI VPINBALL_STATUS VPinballSetLayback(float layback);  // Layback distortion (-90 to 90 degrees, default 0)
VPINBALLAPI float VPinballGetLayback();

// Camera Position (in centimeters, relative to table bottom center)
VPINBALLAPI VPINBALL_STATUS VPinballSetViewX(float x);   // Camera X position (cm, default 0)
VPINBALLAPI float VPinballGetViewX();
VPINBALLAPI VPINBALL_STATUS VPinballSetViewY(float y);   // Camera Y position (cm, default 20)
VPINBALLAPI float VPinballGetViewY();
VPINBALLAPI VPINBALL_STATUS VPinballSetViewZ(float z);   // Camera Z / height (cm, default 70)
VPINBALLAPI float VPinballGetViewZ();
VPINBALLAPI VPINBALL_STATUS VPinballSetViewScaleX(float scaleX);   // Scene scale along playfield width axis (0.5-1.5, default 1)
VPINBALLAPI float VPinballGetViewScaleX();
VPINBALLAPI VPINBALL_STATUS VPinballSetViewScaleY(float scaleY);   // Scene scale along playfield height axis (0.5-1.5, default 1)
VPINBALLAPI float VPinballGetViewScaleY();
// Call when the camera / lighting editing UI closes: re-enables the static prepass the live setters suspended
// (it re-renders once with the final values). No-op when nothing was tweaked.
VPINBALLAPI VPINBALL_STATUS VPinballCommitLiveTweaks();

// Table Info

VPINBALLAPI const char* VPinballGetTableName();
VPINBALLAPI const char* VPinballGetTableVersion();

// NVRAM (PinMAME-emulated ROM tables only). Reads the running emulator's
// in-memory NVRAM. Returns the number of bytes written to `buffer`.
//
//   buffer       caller-provided buffer
//   maxBytes     size of `buffer`
//   isNvramTable [out] 1 if a PinMAME Controller is currently running (ROM
//                table); 0 for EM / original VPX-only tables.
//
// Returns 0 when isNvramTable=0 or when no bytes are available yet.
VPINBALLAPI int VPinballGetNVRAM(uint8_t* buffer, int maxBytes, int* isNvramTable);

// Always-on gameplay counters for the running session (score-submission
// plausibility): simulated session ms (pause excluded), ms with any ball in
// motion, and balls destroyed (drains/locks). Independent of the replay
// setting. Returns 1 with the values filled, 0 when no table is running.
VPINBALLAPI int VPinballGetPlayStats(uint32_t* wallMs, uint32_t* activeMs, uint32_t* ballsPlayed);

// Tournament games (Pocket Pinball tournaments, part 4, 3.7): whether the input
// lock is on, whether a ball has moved (information only, the lock does not use
// it), how many inputs the lock blocked, and how many Start and credit presses
// it delivered (more than one Start sends the game to review). Returns 1 with
// the values filled, 0 when no table is running.
VPINBALLAPI int VPinballGetTournamentState(int* locked, int* underway, uint32_t* blockedCount, uint32_t* startPresses, uint32_t* creditPresses);

// Play recording sent with a score (playcheck). Call before the table starts: the ROM memory bytes that hold the
// scores and game state (from the app's map files), or for a table without a ROM the script variable with its scores.
// A variable name means the scores always come from the script; null reads it only when no PinMAME controller runs.
// The engine tries the given name first, then Score, PlayerScore, Scores, P1Score, TheScore.
VPINBALLAPI int VPinballSetPlayCheck(const int* addresses, int count, const char* scoreName);
// The recording so far, with the ROM's memory at this moment added. A malloc'ed buffer of *length bytes, freed with
// VPinballFreePlayCheckLog; null when no table is running.
VPINBALLAPI char* VPinballCopyPlayCheckLog(int* length);
VPINBALLAPI void VPinballFreePlayCheckLog(char* log);
// The newest second of the recording: its game time and score part, for the messages sent to the server during a
// tournament game. Returns 1 when there is one, 0 otherwise.
VPINBALLAPI int VPinballGetPlayCheckBeat(uint32_t* ms, char* tail, int maxTail);

// Live versus. Set before the table starts; the rest answers nothing unless it was on.
VPINBALLAPI int VPinballSetVersus(int on);
// Each returns malloc'd memory, or null when there is nothing (yet). Free with VPinballFreeVersus.
VPINBALLAPI char* VPinballCopyVersusLayout(int* length);
VPINBALLAPI uint8_t* VPinballCopyVersusState(int* length);
// Null until it has been taken. length: how many numbers. What they are: see VersusLink::Picture.
VPINBALLAPI uint32_t* VPinballCopyVersusPicture(int* length);
VPINBALLAPI void VPinballFreeVersus(void* p);
// Attacks at work on this table: 1 tired flippers, 2 swapped buttons, 4 magnet, 8 shaking cabinet. Not attacks: 16 the
// Start button does nothing, 32 the loading screen goes, so that no more photos are taken.
VPINBALLAPI int VPinballSetVersusEffects(uint32_t effects);
// Before the table starts or later: on an upright screen the table fills the room from top to bottom, shares of the height.
VPINBALLAPI int VPinballSetVersusRoom(float top, float bottom);
// The ball being played, as the script of a table without a ROM counts it. 0: none, or not known.
VPINBALLAPI int VPinballGetVersusBall(void);

// First-run NVRAM generation (PinMAME ROM tables). Boots the ROM HEADLESSLY via
// libpinmame (no player / renderer / SDL surface / B2S) to create <rom>.nv when
// it is missing, so the first real launch is immediately playable instead of
// coming up in a factory-reset / no-credits state. romName is the PinMAME game
// name; pinmamePath is the directory containing roms/ and nvram/. Blocks until
// the ROM's NVRAM has initialized (or maxSeconds elapses), then stops the
// emulator (which flushes <rom>.nv). Call OFF the UI thread. Returns 1 if the
// emulator ran, 0 on failure (libpinmame or ROM not found, or already running),
// 2 if the ROM name is not a real PinMAME driver (GAME_NOT_FOUND), or 3 if the
// romset is incomplete/corrupt (required ROM files missing — see
// VPinballGetLastRomLoadError), or 4 if it was cancelled (see below).
VPINBALLAPI int VPinballGenerateNVRAM(const char* romName, const char* pinmamePath, int maxSeconds);

// Nonzero ends a VPinballGenerateNVRAM boot that is running, or the next one, early: it stops
// within one poll and returns 4, and the <rom>.nv PinMAME wrote is not set up (delete it). Set it
// back to 0 before the next boot. Safe from any thread.
VPINBALLAPI void VPinballSetGenerateNVRAMCancelled(int cancelled);

// Comma-joined list of ROM files PinMAME reported missing during the most recent
// VPinballGenerateNVRAM boot (empty string if none). Valid until the next
// VPinballGenerateNVRAM call. Diagnostics for a return value of 3.
VPINBALLAPI const char* VPinballGetLastRomLoadError();

// View Mode

VPINBALLAPI VPINBALL_VIEW_MODE VPinballGetViewMode();
VPINBALLAPI VPINBALL_STATUS VPinballSetViewMode(VPINBALL_VIEW_MODE mode);
VPINBALLAPI VPINBALL_STATUS VPinballCycleViewMode();
VPINBALLAPI VPINBALL_STATUS VPinballToggleScoreView(bool enable, int x, int y, int width, int height);

// The system resized the player's window while a table plays (a phone that folds open, for example): the size in
// window units and in pixels. The picture takes it with the next frame; nothing happens if it has it already.
VPINBALLAPI VPINBALL_STATUS VPinballPlayerResized(int width, int height, int pixelWidth, int pixelHeight);
// The source size of what drew into the ScoreView on the last frame, 0x0 when nothing did
// (the engine then leaves the panel out, so an empty panel shows nothing).
VPINBALLAPI VPINBALL_STATUS VPinballGetScoreViewSourceSize(int* width, int* height);
// When the source size covers a PUP video with the score underneath, the size of the score
// layout alone, so the host can keep the score as wide as it is without a video. Else 0x0.
VPINBALLAPI VPINBALL_STATUS VPinballGetScoreViewScoreSize(int* width, int* height);

// ScoreView capture (async: call Capture, then poll Get until it returns SUCCESS)
VPINBALLAPI VPINBALL_STATUS VPinballCaptureScoreView();
VPINBALLAPI VPINBALL_STATUS VPinballGetScoreViewCapture(int* width, int* height, uint32_t* pixels, int maxPixels);

// Audio Volume (0-100)

VPINBALLAPI VPINBALL_STATUS VPinballSetMusicVolume(int volume);
VPINBALLAPI VPINBALL_STATUS VPinballSetSoundVolume(int volume);
VPINBALLAPI int VPinballGetMusicVolume();
VPINBALLAPI int VPinballGetSoundVolume();
VPINBALLAPI VPINBALL_STATUS VPinballSetPinmameVolume(int volume);
VPINBALLAPI int VPinballGetPinmameVolume();

// Table control
VPINBALLAPI VPINBALL_STATUS VPinballResetTable();

// Direct PinMAME switch write. Bypasses the keyboard / SDL path so the host
// can drive switches as level signals (e.g. coin-door latch) regardless of
// the table script's toggleKeyCoinDoor / momentary mode. state: 0 = inactive,
// non-zero = active. Returns FAILURE when no PinMAME Controller is currently
// running (EM / original VPX-only tables).
VPINBALLAPI VPINBALL_STATUS VPinballSetSwitch(int switchNum, int state);

// Direct PinMAME switch read. Returns 0 or 1 for the live matrix bit (after
// per-table polarity inversion applied by core_getSw). Returns -1 if no
// Controller is currently running. Used by the host to seed UI state — e.g.
// reading sw 22 at Service-screen entry to know whether the coin door is
// open or closed in the ROM's view.
VPINBALLAPI int VPinballGetSwitch(int switchNum);

