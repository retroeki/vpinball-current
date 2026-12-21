// license:GPLv3+

// VPMU plugin: Stern SPIKE 2 (and Chicago Gaming / Pedretti) through VPMUnleashed's libpinmame (libvpmu.so).
//
// It is this VPX's PinMAME plugin (plugins/pinmame) under its own id ("VPMU") and script name ("VPMU.Controller"),
// as VPMU's own VPX plugin is VPX 10.9's. Differences from plugins/pinmame:
//   - libvpmu.so is loaded the first time a table makes a VPMU.Controller (VpmuLib.h): no other table loads it
//   - libvpmu speaks VPX 10.9's plugin messages: MsgAdapter.h translates displays and audio to this VPX's
//   - the script classes are registered as VPMUController, VPMUGame, ... (VPX keeps the first class of a name, and
//     plugins/pinmame registers Controller, Game, ... first)
//   - when the table names its game, the system script it needs (spike2.vbs) is added to the table's script (RunScript)
//   - the host messages (VPINBALL GET_NVRAM, SET_SWITCH, GET_SWITCH) are only answered while a VPMU game runs, so the
//     PinMAME plugin's answers are untouched for every other table

#include "common.h"
#include "plugins/MsgPlugin.h"
#include "plugins/LoggingPlugin.h"
#include "plugins/ScriptablePlugin.h"
#include "plugins/ControllerPlugin.h"
#include "plugins/VPXPlugin.h"

#include <filesystem>
#include <cassert>
#include <charconv>
#include <cstring>
#include <unordered_map>

using namespace std::string_literals;

#include "Rom.h"
#include "Roms.h"
#include "Settings.h"
#include "GameSettings.h"
#include "Game.h"
#include "Games.h"
#include "ControllerSettings.h"
#include "Controller.h"
#include "MsgAdapter.h"
#include "SystemScript.h"

namespace VPMU {

///////////////////////////////////////////////////////////////////////////////////////////////////
// Scriptable object definitions

#define PSC_VAR_SET_Rom(variant, value) PSC_VAR_SET_object(Rom, variant, value)
PSC_CLASS_START(Rom)
   PSC_PROP_R(Rom, string, Name)
   PSC_PROP_R(Rom, int32, State)
   PSC_PROP_R(Rom, string, StateDescription)
   PSC_PROP_R(Rom, int32, Length)
   PSC_PROP_R(Rom, int32, ExpLength)
   PSC_PROP_R(Rom, int32, Checksum)
   PSC_PROP_R(Rom, int32, ExpChecksum)
   PSC_PROP_R(Rom, int32, Flags)
   //PSC_FUNCTION0(Rom, void, Audit) // not yet supported (2 functions with the same name, matched by their arguments)
   PSC_FUNCTION1(Rom, void, Audit, bool)
PSC_CLASS_END(Rom)

PSC_CLASS_START(Roms)
PSC_CLASS_END(Roms)

#define PSC_VAR_SET_Settings(variant, value) PSC_VAR_SET_object(Settings, variant, value)
PSC_CLASS_START(Settings)
   PSC_PROP_RW_ARRAY1(Settings, int, Value, string)
PSC_CLASS_END(Settings)

#define PSC_VAR_SET_GameSettings(variant, value) PSC_VAR_SET_object(GameSettings, variant, value)
PSC_CLASS_START(GameSettings)
   PSC_PROP_RW_ARRAY1(GameSettings, int, Value, string)
PSC_CLASS_END(GameSettings)

#define PSC_VAR_SET_Game(variant, value) PSC_VAR_SET_object(Game, variant, value)
PSC_CLASS_START(Game)
   PSC_PROP_R(Game, string, Name)
   PSC_PROP_R(Game, string, Description)
   PSC_PROP_R(Game, string, Year)
   PSC_PROP_R(Game, string, Manufacturer)
   PSC_PROP_R(Game, string, CloneOf)
   PSC_PROP_R(Game, GameSettings, Settings)
PSC_CLASS_END(Game)

PSC_CLASS_START(Games)
PSC_CLASS_END(Games)

PSC_CLASS_START(ControllerSettings)
PSC_CLASS_END(ControllerSettings)

PSC_ARRAY1(ByteArray, uint8, 0)
#define PSC_VAR_SET_ByteArray(variant, value) PSC_VAR_SET_array1(ByteArray, variant, value)
#define PSC_VAR_ByteArray(variant) PSC_VAR_array1(uint8_t, variant)

PSC_ARRAY1(IntArray, int32, 0)
#define PSC_VAR_SET_IntArray(variant, value) PSC_VAR_SET_array1(IntArray, variant, value)

// Map a an array of struct to a 2 dimensions array of int32_t
PSC_ARRAY2(StructArray, int32, 0, 0)
#define PSC_VAR_SET_StructArray2(structType, fieldName1, fieldName2, variant, value) { \
      const unsigned int nDimensions = 2; \
      const std::vector<structType>& vec = (value); \
      const size_t size0 = vec.size(); \
      ScriptArray* array = static_cast<ScriptArray*>(malloc(sizeof(ScriptArray) + nDimensions * sizeof(int) + size0 * (2 * sizeof(int32_t)))); \
      array->Release = [](ScriptArray* me) { free(me); }; \
      array->lengths[0] = static_cast<unsigned int>(vec.size()); \
      array->lengths[1] = 2; \
      int32_t* pData = reinterpret_cast<int32_t*>(&array->lengths[2]); \
      for (size_t i = 0; i < size0; i++, pData += 2) { \
         pData[0] = vec[i].fieldName1; \
         pData[1] = vec[i].fieldName2; \
      } \
      (variant).vArray = array; \
   }
#define PSC_VAR_SET_StructArray3(structType, fieldName1, fieldName2, fieldName3, variant, value) { \
      const unsigned int nDimensions = 3; \
      const std::vector<structType>& vec = (value); \
      const size_t size0 = vec.size(); \
      ScriptArray* array = static_cast<ScriptArray*>(malloc(sizeof(ScriptArray) + nDimensions * sizeof(int) + size0 * (3 * sizeof(int32_t)))); \
      array->Release = [](ScriptArray* me) { free(me); }; \
      array->lengths[0] = static_cast<unsigned int>(vec.size()); \
      array->lengths[1] = 3; \
      int32_t* pData = reinterpret_cast<int32_t*>(&array->lengths[2]); \
      for (size_t i = 0; i < size0; i++, pData += 3) { \
         pData[0] = vec[i].fieldName1; \
         pData[1] = vec[i].fieldName2; \
         pData[2] = vec[i].fieldName3; \
      } \
      (variant).vArray = array; \
   }

#define PSC_PROP_R_StructArray2(className, type, fieldName1, fieldName2, name) \
   members.push_back( { { #name }, { "StructArray" }, 0, { }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_StructArray2(type, fieldName1, fieldName2, *pRet, static_cast<className*>(me)->Get##name()); } });

#define PSC_PROP_R_StructArray3(className, type, fieldName1, fieldName2, fieldName3, name) \
   members.push_back( { { #name }, { "StructArray" }, 0, { }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<className*>(me)->Get##name()); } });
#define PSC_PROP_R_StructArray3_2(className, type, fieldName1, fieldName2, fieldName3, name, arg1, arg2) \
   members.push_back( { { #name }, { "StructArray" }, 2, { { #arg1 }, { #arg2 } }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<className*>(me)->Get##name( PSC_VAR_##arg1(pArgs[0]), PSC_VAR_##arg2(pArgs[1]) )); } } );
#define PSC_PROP_R_StructArray3_3(className, type, fieldName1, fieldName2, fieldName3, name, arg1, arg2, arg3) \
   members.push_back( { { #name }, { "StructArray"}, 3, { { #arg1 }, { #arg2 }, { #arg3 } }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<className*>(me)->Get##name( PSC_VAR_##arg1(pArgs[0]), PSC_VAR_##arg2(pArgs[1]), PSC_VAR_##arg3(pArgs[2]) )); } } );
#define PSC_PROP_R_StructArray3_4(className, type, fieldName1, fieldName2, fieldName3, name, arg1, arg2, arg3, arg4) \
   members.push_back( { { #name }, { "StructArray" }, 4, { { #arg1 }, { #arg2 }, { #arg3 }, { #arg4 } }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<className*>(me)->Get##name( PSC_VAR_##arg1(pArgs[0]), PSC_VAR_##arg2(pArgs[1]), PSC_VAR_##arg3(pArgs[2]), PSC_VAR_##arg4(pArgs[3]) )); } } );


PSC_CLASS_START(Controller)
   // Overall setup
   PSC_PROP_R(Controller, string, Version)
   PSC_PROP_RW(Controller, string, GameName)
   PSC_PROP_R(Controller, string, ROMName)
   PSC_PROP_RW(Controller, string, SplashInfoLine)
   PSC_PROP_RW(Controller, bool, ShowTitle)
   PSC_PROP_RW(Controller, bool, HandleKeyboard)
   PSC_PROP_RW(Controller, int32, HandleMechanics)
   PSC_PROP_RW_ARRAY1(Controller, int32, SolMask, int)
   // Run/Pause/Stop
   PSC_FUNCTION0(Controller, void, Run)
   PSC_FUNCTION1(Controller, void, Run, int32)
   PSC_FUNCTION2(Controller, void, Run, int32, int)
   PSC_PROP_W(Controller, double, TimeFence)
   PSC_PROP_R(Controller, bool, Running)
   PSC_PROP_RW(Controller, bool, Pause)
   PSC_FUNCTION0(Controller, void, Stop)
   PSC_PROP_RW(Controller, bool, Hidden)
   // Emulated machine state access
   PSC_PROP_RW_ARRAY1(Controller, bool, Switch, int)
   PSC_PROP_W_ARRAY1(Controller, int32, Mech, int)
   PSC_PROP_R_ARRAY1(Controller, int32, GetMech, int)
   PSC_PROP_R_ARRAY1(Controller, bool, Lamp, int)
   PSC_PROP_R_ARRAY1(Controller, bool, LampCallback, int)
   PSC_PROP_R_ARRAY1(Controller, bool, Solenoid, int)
   PSC_FUNCTION2(Controller, void, B2SSetScore, int, int)
   PSC_FUNCTION2(Controller, void, B2SSetData, int, int)
   PSC_PROP_R_ARRAY1(Controller, int32, GIString, int)
   PSC_PROP_RW_ARRAY1(Controller, int32, Dip, int)
   PSC_PROP_R(Controller, ByteArray, NVRAM)
   PSC_PROP_R_StructArray3(Controller, PinmameNVRAMState, nvramNo, oldStat, currStat, ChangedNVRAM);
   PSC_PROP_R_StructArray2(Controller, PinmameLampState, lampNo, state, ChangedLamps);
   PSC_PROP_R_StructArray2(Controller, PinmameGIState, giNo, state, ChangedGIStrings);
   PSC_PROP_R_StructArray2(Controller, PinmameSolenoidState, solNo, state, ChangedSolenoids);
   PSC_PROP_R_StructArray2(Controller, PinmameSoundCommand, sndNo, sndNo, NewSoundCommands); // 2nd field is unused
   PSC_PROP_R_StructArray3_2(Controller, PinmameLEDState, ledNo, chgSeg, state, ChangedLEDs, int, int);
   PSC_PROP_R_StructArray3_3(Controller, PinmameLEDState, ledNo, chgSeg, state, ChangedLEDs, int, int, int);
   PSC_PROP_R_StructArray3_4(Controller, PinmameLEDState, ledNo, chgSeg, state, ChangedLEDs, int, int, int, int);
   PSC_PROP_R(Controller, int, RawDmdWidth)
   PSC_PROP_R(Controller, int, RawDmdHeight)
   PSC_PROP_R(Controller, ByteArray, RawDmdPixels)
   PSC_PROP_R(Controller, IntArray, RawDmdColoredPixels)
   // Overall information
   PSC_PROP_R_ARRAY1(Controller, Game, Games, string)
   // Deprecated properties
   PSC_PROP_RW(Controller, bool, DoubleSize)
   PSC_PROP_RW(Controller, bool, LockDisplay)
   PSC_PROP_RW(Controller, bool, ShowFrame)
   PSC_PROP_RW(Controller, bool, ShowDMDOnly)
   PSC_PROP_RW(Controller, bool, ShowTitle)
   PSC_PROP_RW(Controller, int, FastFrames)
   PSC_PROP_RW(Controller, bool, IgnoreRomCrc)
   PSC_PROP_RW(Controller, bool, CabinetMode)
   PSC_PROP_RW(Controller, int, SoundMode)
   PSC_FUNCTION0(Controller, void, ShowOptsDialog)
   PSC_FUNCTION1(Controller, void, ShowOptsDialog, int32)
   // Custom property to allow host to identify the object as the plugin version
   members.push_back({ { "IsPlugin" }, { "bool" }, 0, {}, [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { pRet->vBool = true; } });
PSC_CLASS_END(Controller)


///////////////////////////////////////////////////////////////////////////////////////////////////
// Script type names: VPX keeps the first class registered under a name, and plugins/pinmame registers the same C++
// classes first, so this plugin's are registered as VPMU<name> (members that return or take them follow)

static const char* ScriptTypeName(const char* name)
{
   static const std::unordered_map<std::string, const char*> renamed = {
      { "Rom", "VPMURom" },
      { "Roms", "VPMURoms" },
      { "Settings", "VPMUSettings" },
      { "GameSettings", "VPMUGameSettings" },
      { "Game", "VPMUGame" },
      { "Games", "VPMUGames" },
      { "ControllerSettings", "VPMUControllerSettings" },
      { "Controller", "VPMUController" },
      { "ByteArray", "VPMUByteArray" },
      { "IntArray", "VPMUIntArray" },
      { "StructArray", "VPMUStructArray" },
   };
   if (name == nullptr)
      return name;
   const auto it = renamed.find(name);
   return it == renamed.end() ? name : it->second;
}

static void RenameScriptClass(ScriptClassDef* scd)
{
   scd->name.name = ScriptTypeName(scd->name.name);
   for (unsigned int i = 0; i < scd->nMembers; i++)
   {
      ScriptClassMemberDef& m = scd->members[i];
      m.type.name = ScriptTypeName(m.type.name);
      for (unsigned int j = 0; j < PSC_CALL_MAX_ARG_COUNT; j++)
         m.callArgType[j].name = ScriptTypeName(m.callArgType[j].name);
   }
}


///////////////////////////////////////////////////////////////////////////////////////////////////
// Plugin interface

static const MsgPluginAPI* msgApi = nullptr;
static ScriptablePluginAPI* scriptApi = nullptr;

static uint32_t endpointId;

static Controller* controller = nullptr;
static bool libMsgApiSet = false;

// Host messages, as plugins/pinmame answers them (payloads must match the host's declarations in VPinballLib_C.cpp).
// This plugin loads after plugins/pinmame, so its handlers run after that plugin's: they only write while a VPMU
// controller exists, leaving that plugin's answers as they are for every other table.
struct PinMAMENvramQuery {
   uint8_t* buffer;
   int maxBytes;
   int bytesWritten;
   int isNvramTable;
};
static unsigned int getNvramMsgId = 0;
static void OnGetNvramRequest(const unsigned int /*msgId*/, void* /*context*/, void* msgData)
{
   PinMAMENvramQuery* q = static_cast<PinMAMENvramQuery*>(msgData);
   if (q == nullptr || controller == nullptr)
      return;
   q->bytesWritten = 0;
   q->isNvramTable = 1;
   if (q->buffer == nullptr || q->maxBytes <= 0)
      return;
   const auto bytes = controller->GetNVRAM();
   const int n = static_cast<int>(bytes.size());
   const int copyBytes = (n < q->maxBytes) ? n : q->maxBytes;
   memcpy(q->buffer, bytes.data(), copyBytes);
   q->bytesWritten = copyBytes;
}

struct PinMAMESwitchSet {
   int switchNum;
   int state;
   int handled;
};
static unsigned int setSwitchMsgId = 0;
static void OnSetSwitchRequest(const unsigned int /*msgId*/, void* /*context*/, void* msgData)
{
   PinMAMESwitchSet* s = static_cast<PinMAMESwitchSet*>(msgData);
   if (s == nullptr || controller == nullptr)
      return;
   controller->SetSwitch(s->switchNum, s->state != 0);
   s->handled = 1;
}

struct PinMAMESwitchGet {
   int switchNum;
   int value;
   int handled;
};
static unsigned int getSwitchMsgId = 0;
static void OnGetSwitchRequest(const unsigned int /*msgId*/, void* /*context*/, void* msgData)
{
   PinMAMESwitchGet* g = static_cast<PinMAMESwitchGet*>(msgData);
   if (g == nullptr || controller == nullptr)
      return;
   g->value = controller->GetSwitch(g->switchNum) ? 1 : 0;
   g->handled = 1;
}

PSC_ERROR_IMPLEMENT(scriptApi); // Implement script error

LPI_IMPLEMENT // Implement shared log support

MSGPI_BOOL_VAL_SETTING(enableSoundProp, "Sound", "Enable Sound", "Enable sound emulation", true, true);
MSGPI_STRING_VAL_SETTING(pinMAMEPathProp, "PinMAMEPath", "PinMAME Path", "Folder that contains PinMAME subfolders (roms, nvram, ...)", true, "", 1024);
MSGPI_INT_VAL_SETTING(cheatProp, "Cheat", "Cheat Mode", "", true, 0, 0xFFFF, 0);
MSGPI_INT_VAL_SETTING(audioSampleRateProp, "AudioSampleRate", "Audio Sample Rate (Hz)",
   "Output sample rate from VPMU, in Hz. 0 = auto (48000 on Android, matching the audio device).", true, 0, 96000, 0);

void PINMAMECALLBACK OnLogMessage(PINMAME_LOG_LEVEL logLevel, const char* format, va_list args, void* const pUserData)
{
   va_list args_copy;
   va_copy(args_copy, args);
   int size = vsnprintf(nullptr, 0, format, args_copy);
   va_end(args_copy);
   if (size > 0) {
      char* const buffer = static_cast<char*>(malloc(size + 1));
      vsnprintf(buffer, size + 1, format, args);
      if (strncmp(buffer, "Average FPS:", 12) == 0)
      {
         // Skip as the FPS does not correspond to anything here
      }
      else if (logLevel == PINMAME_LOG_LEVEL_INFO)
      {
         LOGI("%s", buffer);
      }
      else if (logLevel == PINMAME_LOG_LEVEL_ERROR)
      {
         LOGE("%s", buffer);
      }
      free(buffer);
   }
}


///////////////////////////////////////////////////////////////////////////////////////////////////
// Audio: libvpmu streams it as messages (MsgAdapter translates them); the per-game sound setting gates them there

static bool g_runtimeSoundEnabled = true;

void SetRuntimeSoundEnabled(bool enabled)
{
   g_runtimeSoundEnabled = enabled;
   MsgAdapterSetSoundEnabled(enableSoundProp_Val && g_runtimeSoundEnabled);
}


///////////////////////////////////////////////////////////////////////////////////////////////////
// Overall game messages

static Controller* systemScriptController = nullptr; // the controller whose table got its system script

static void OnControllerGameStart(Controller*)
{
   assert(controller->GetRunning());
}

static void OnControllerGameEnd(Controller*)
{
}

// The table's script gets the system script its game needs (spike2.vbs, cgc.vbs) when it names the game, once per
// controller: VPX runs it in the table's script (RunScript) before the naming returns, so the script's next line has it
static void OnControllerGameNamed(Controller* named)
{
   if (named == systemScriptController)
      return;
   systemScriptController = named;
   const char* const sourceFile = PinmameGetGameSourceFile(named->GetROMName().c_str());
   const string system = SystemScriptFor(sourceFile ? sourceFile : "");
   if (system.empty())
      return;
   const string script = SystemScriptContribution(system);
   if (script.empty())
   {
      LOGE("%s needs the %s system script, and this plugin was built without it", named->GetROMName().c_str(), system.c_str());
      return;
   }
   VPXPluginAPI* vpxApi = nullptr;
   const unsigned int getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API);
   msgApi->BroadcastMsg(endpointId, getVpxApiId, &vpxApi);
   msgApi->ReleaseMsgID(getVpxApiId);
   if (vpxApi == nullptr || vpxApi->RunScript == nullptr)
   {
      LOGE("VPX gives no RunScript: %s's system script is not added", named->GetROMName().c_str());
      return;
   }
   LOGI("Adding the %s system script (built in) to the table's script for %s", system.c_str(), named->GetROMName().c_str());
   vpxApi->RunScript(script.c_str());
}

static void OnControllerDestroyed(Controller* destroyed)
{
   if (systemScriptController == destroyed)
      systemScriptController = nullptr;
   controller = nullptr;
}

}


///////////////////////////////////////////////////////////////////////////////////////////////////
// Plugin lifecycle

using namespace VPMU;

MSGPI_EXPORT void MSGPIAPI VPMUPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   controller = nullptr;
   endpointId = sessionId;
   msgApi = api;

   LPISetup(endpointId, msgApi);

   msgApi->RegisterSetting(endpointId, &enableSoundProp);
   msgApi->RegisterSetting(endpointId, &pinMAMEPathProp);
   msgApi->RegisterSetting(endpointId, &cheatProp);
   msgApi->RegisterSetting(endpointId, &audioSampleRateProp);

   // Contribute our API to the script engine, under VPMU type names
   const unsigned int getScriptApiId = msgApi->GetMsgID(SCRIPTPI_NAMESPACE, SCRIPTPI_MSG_GET_API);
   msgApi->BroadcastMsg(endpointId, getScriptApiId, &scriptApi);
   msgApi->ReleaseMsgID(getScriptApiId);
   auto regLambda = [&](ScriptClassDef* scd) { RenameScriptClass(scd); scriptApi->RegisterScriptClass(scd); };
   auto arrayLambda = [&](ScriptArrayDef* sad) { sad->name.name = ScriptTypeName(sad->name.name); scriptApi->RegisterScriptArrayType(sad); };
   RegisterRomSCD(regLambda);
   RegisterRomsSCD(regLambda);
   RegisterGameSCD(regLambda);
   RegisterGamesSCD(regLambda);
   RegisterSettingsSCD(regLambda);
   RegisterGameSettingsSCD(regLambda);
   RegisterControllerSCD(regLambda);
   RegisterControllerSettingsSCD(regLambda);
   RegisterByteArraySCD(arrayLambda);
   RegisterIntArraySCD(arrayLambda);
   RegisterStructArraySCD(arrayLambda);
   Controller_SCD->CreateObject = []() -> void*
   {
      assert(controller == nullptr); // We do not support having multiple instance running concurrently

      // libvpmu.so is loaded here, by the first table that makes a VPMU.Controller
      std::string error;
      if (!VpmuLibLoad(error))
      {
         LOGE("VPMU: %s", error.c_str());
         PSC_FAIL("VPMU: %s", error.c_str());
         return nullptr;
      }
      if (!libMsgApiSet)
      {
         PinmameSetMsgAPI(static_cast<MsgPluginAPI*>(MsgAdapterCreate(msgApi, endpointId)), endpointId);
         libMsgApiSet = true;
      }

      g_runtimeSoundEnabled = true;
      MsgAdapterSetSoundEnabled(enableSoundProp_Val);

      int requestedSampleRate = audioSampleRateProp_Val;
      if (requestedSampleRate <= 0)
      {
#ifdef __ANDROID__
         requestedSampleRate = 48000;
#else
         requestedSampleRate = 44100;
#endif
      }
      LOGI("VPMU audio sample rate: %d Hz (user setting: %d, 0=auto)", requestedSampleRate, audioSampleRateProp_Val);

      // libvpmu streams audio as messages when it has a message API, so no audio callbacks
      PinmameConfig config = {
         PINMAME_AUDIO_FORMAT_INT16,
         requestedSampleRate,
         "",
         NULL, // State update
         NULL, // Display available
         NULL, // Display updated
         NULL, // Audio available
         NULL, // Audio updated
         NULL, // Mech available
         NULL, // Mech updated
         NULL, // Solenoid updated
         NULL, // Console updated
         NULL, // Is key pressed
         &OnLogMessage,
         NULL, // Sound command
      };

      // PinMAME folder: beside the table, else the setting, else the app's preferences folder
      string pinmamePath;
      VPXPluginAPI* vpxApi = nullptr;
      unsigned int getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API);
      msgApi->BroadcastMsg(endpointId, getVpxApiId, &vpxApi);
      msgApi->ReleaseMsgID(getVpxApiId);
      if (vpxApi != nullptr)
      {
         VPXTableInfo tableInfo;
         vpxApi->GetTableInfo(&tableInfo);
         std::filesystem::path tablePath = tableInfo.path;
         pinmamePath = find_case_insensitive_directory_path(tablePath.parent_path().string() + PATH_SEPARATOR_CHAR + "pinmame");
      }
      if (pinmamePath.empty())
      {
         pinmamePath = pinMAMEPathProp_Get();
         if (!pinmamePath.empty() && !pinmamePath.ends_with(PATH_SEPARATOR_CHAR))
            pinmamePath += PATH_SEPARATOR_CHAR;
      }
      if (pinmamePath.empty())
      {
         #if (defined(__APPLE__) && ((defined(TARGET_OS_IOS) && TARGET_OS_IOS) || (defined(TARGET_OS_TV) && TARGET_OS_TV))) || defined(__ANDROID__)
            if (vpxApi != nullptr)
            {
               VPXInfo vpxInfo;
               vpxApi->GetVpxInfo(&vpxInfo);
               pinmamePath = find_case_insensitive_directory_path(vpxInfo.prefPath + "pinmame"s);
            }
            else {
               LOGE("PinMAME path is not defined.");
            }
         #elif defined(__APPLE__) || defined(__linux__)
            pinmamePath = string(getenv("HOME")) + PATH_SEPARATOR_CHAR + ".pinmame" + PATH_SEPARATOR_CHAR;
         #else
            LOGE("PinMAME path is not defined.");
         #endif
      }
      strncpy_s(const_cast<char*>(config.vpmPath), PINMAME_MAX_PATH, pinmamePath.c_str());

      Controller* pController = new Controller(msgApi, endpointId, config);
      pController->SetOnDestroyHandler(OnControllerDestroyed);
      pController->SetOnGameStartHandler(OnControllerGameStart);
      pController->SetOnGameEndHandler(OnControllerGameEnd);
      pController->SetOnGameNamedHandler(OnControllerGameNamed);
      pController->SetCheat(cheatProp_Val);
      controller = pController;

      return static_cast<void*>(pController);
   };
   scriptApi->SubmitTypeLibrary();
   scriptApi->SetCOMObjectOverride("VPMU.Controller", Controller_SCD);

   getNvramMsgId = msgApi->GetMsgID("VPINBALL", "GET_NVRAM");
   msgApi->SubscribeMsg(endpointId, getNvramMsgId, &OnGetNvramRequest, nullptr);
   setSwitchMsgId = msgApi->GetMsgID("VPINBALL", "SET_SWITCH");
   msgApi->SubscribeMsg(endpointId, setSwitchMsgId, &OnSetSwitchRequest, nullptr);
   getSwitchMsgId = msgApi->GetMsgID("VPINBALL", "GET_SWITCH");
   msgApi->SubscribeMsg(endpointId, getSwitchMsgId, &OnGetSwitchRequest, nullptr);
}

MSGPI_EXPORT void MSGPIAPI VPMUPluginUnload()
{
   if (libMsgApiSet)
   {
      PinmameSetMsgAPI(nullptr, 0);
      MsgAdapterDestroy();
      libMsgApiSet = false;
   }

   if (getNvramMsgId != 0) {
      msgApi->UnsubscribeMsg(getNvramMsgId, &OnGetNvramRequest);
      msgApi->ReleaseMsgID(getNvramMsgId);
      getNvramMsgId = 0;
   }
   if (setSwitchMsgId != 0) {
      msgApi->UnsubscribeMsg(setSwitchMsgId, &OnSetSwitchRequest);
      msgApi->ReleaseMsgID(setSwitchMsgId);
      setSwitchMsgId = 0;
   }
   if (getSwitchMsgId != 0) {
      msgApi->UnsubscribeMsg(getSwitchMsgId, &OnGetSwitchRequest);
      msgApi->ReleaseMsgID(getSwitchMsgId);
      getSwitchMsgId = 0;
   }

   scriptApi->SetCOMObjectOverride("VPMU.Controller", nullptr);
   // TODO we should unregister the script API contribution (as plugins/pinmame)
   msgApi = nullptr;
}
