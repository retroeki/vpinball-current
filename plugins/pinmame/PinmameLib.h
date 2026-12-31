// license:GPLv3+

#pragma once

// Stern's SPIKE 1 games (Ghostbusters, KISS, Game of Thrones, ...) are only in a PinMAME much newer than the libpinmame
// this plugin is linked with. Rather than moving every table to that PinMAME, a second library holds just those games:
// libpinmame_spike1.so (built by platforms/android-arm64-v8a/pinmame-spike1.sh). It has the same Pinmame* C API, so every call of this plugin
// goes through the function table below, which points to the linked libpinmame unless a table asks for a game that only
// the SPIKE 1 library has (see Controller::SetGameName). The library is dlopen'd with RTLD_LOCAL the first time that
// happens, so its symbols never meet libpinmame's, and a table of any other system never loads it.

#include "libpinmame.h"

#include <string>

#define PINMAME_LIB_FUNCTIONS(X) \
   X(GetGame) \
   X(SetConfig) \
   X(SetCheat) \
   X(GetHandleKeyboard) \
   X(SetHandleKeyboard) \
   X(GetHandleMechanics) \
   X(SetHandleMechanics) \
   X(Run) \
   X(IsRunning) \
   X(Pause) \
   X(IsPaused) \
   X(Stop) \
   X(SetTimeFence) \
   X(GetSwitch) \
   X(SetSwitch) \
   X(GetSolenoidMask) \
   X(SetSolenoidMask) \
   X(GetModOutputType) \
   X(SetModOutputType) \
   X(GetMech) \
   X(SetMech) \
   X(GetDIP) \
   X(SetDIP) \
   X(GetSolenoid) \
   X(GetLamp) \
   X(GetGI) \
   X(GetMaxNVRAM) \
   X(GetNVRAM) \
   X(GetChangedNVRAM) \
   X(GetMaxSoundCommands) \
   X(GetNewSoundCommands) \
   X(GetMaxLamps) \
   X(GetChangedLamps) \
   X(GetMaxLEDs) \
   X(GetChangedLEDs) \
   X(GetMaxGIs) \
   X(GetChangedGIs) \
   X(GetMaxSolenoids) \
   X(GetChangedSolenoids) \
   X(SetMsgAPI)

// Not in the SPIKE 1 library: null when it is the one in use
#define PINMAME_LIB_MAIN_ONLY_FUNCTIONS(X) \
   X(SetSoundMode)

namespace PinMAME {

// PinmameGetGame is GetGame here, and so on
struct PinmameLib
{
#define PINMAME_LIB_MEMBER(name) decltype(&::Pinmame##name) name = nullptr;
   PINMAME_LIB_FUNCTIONS(PINMAME_LIB_MEMBER)
   PINMAME_LIB_MAIN_ONLY_FUNCTIONS(PINMAME_LIB_MEMBER)
#undef PINMAME_LIB_MEMBER
   // Only in the SPIKE 1 library, and not in one built before spike1-scores.patch: null then
   int (*GetSpike1Scores)(int64_t* scores, int maxScores, int* ball) = nullptr;
};

// The library in use, libpinmame unless SetPinmameLib chose the other one
extern PinmameLib g_pinmame;

const PinmameLib& MainPinmameLib();

// Loads the SPIKE 1 library once (later calls return the first result). Null, with the reason, if it is missing or lacks a function
const PinmameLib* Spike1PinmameLib(std::string& error);

void SetPinmameLib(const PinmameLib& lib);
bool IsSpike1LibInUse();

}

// PinmameLib.cpp, which fills the tables, defines PINMAME_LIB_NO_REDIRECT
#ifndef PINMAME_LIB_NO_REDIRECT
#define PinmameGetGame PinMAME::g_pinmame.GetGame
#define PinmameSetConfig PinMAME::g_pinmame.SetConfig
#define PinmameSetCheat PinMAME::g_pinmame.SetCheat
#define PinmameGetHandleKeyboard PinMAME::g_pinmame.GetHandleKeyboard
#define PinmameSetHandleKeyboard PinMAME::g_pinmame.SetHandleKeyboard
#define PinmameGetHandleMechanics PinMAME::g_pinmame.GetHandleMechanics
#define PinmameSetHandleMechanics PinMAME::g_pinmame.SetHandleMechanics
#define PinmameRun PinMAME::g_pinmame.Run
#define PinmameIsRunning PinMAME::g_pinmame.IsRunning
#define PinmamePause PinMAME::g_pinmame.Pause
#define PinmameIsPaused PinMAME::g_pinmame.IsPaused
#define PinmameStop PinMAME::g_pinmame.Stop
#define PinmameSetTimeFence PinMAME::g_pinmame.SetTimeFence
#define PinmameGetSwitch PinMAME::g_pinmame.GetSwitch
#define PinmameSetSwitch PinMAME::g_pinmame.SetSwitch
#define PinmameGetSolenoidMask PinMAME::g_pinmame.GetSolenoidMask
#define PinmameSetSolenoidMask PinMAME::g_pinmame.SetSolenoidMask
#define PinmameGetModOutputType PinMAME::g_pinmame.GetModOutputType
#define PinmameSetModOutputType PinMAME::g_pinmame.SetModOutputType
#define PinmameGetMech PinMAME::g_pinmame.GetMech
#define PinmameSetMech PinMAME::g_pinmame.SetMech
#define PinmameGetDIP PinMAME::g_pinmame.GetDIP
#define PinmameSetDIP PinMAME::g_pinmame.SetDIP
#define PinmameGetSolenoid PinMAME::g_pinmame.GetSolenoid
#define PinmameGetLamp PinMAME::g_pinmame.GetLamp
#define PinmameGetGI PinMAME::g_pinmame.GetGI
#define PinmameGetMaxNVRAM PinMAME::g_pinmame.GetMaxNVRAM
#define PinmameGetNVRAM PinMAME::g_pinmame.GetNVRAM
#define PinmameGetChangedNVRAM PinMAME::g_pinmame.GetChangedNVRAM
#define PinmameGetMaxSoundCommands PinMAME::g_pinmame.GetMaxSoundCommands
#define PinmameGetNewSoundCommands PinMAME::g_pinmame.GetNewSoundCommands
#define PinmameGetMaxLamps PinMAME::g_pinmame.GetMaxLamps
#define PinmameGetChangedLamps PinMAME::g_pinmame.GetChangedLamps
#define PinmameGetMaxLEDs PinMAME::g_pinmame.GetMaxLEDs
#define PinmameGetChangedLEDs PinMAME::g_pinmame.GetChangedLEDs
#define PinmameGetMaxGIs PinMAME::g_pinmame.GetMaxGIs
#define PinmameGetChangedGIs PinMAME::g_pinmame.GetChangedGIs
#define PinmameGetMaxSolenoids PinMAME::g_pinmame.GetMaxSolenoids
#define PinmameGetChangedSolenoids PinMAME::g_pinmame.GetChangedSolenoids
#define PinmameSetMsgAPI PinMAME::g_pinmame.SetMsgAPI
#define PinmameSetSoundMode PinMAME::g_pinmame.SetSoundMode
#endif
