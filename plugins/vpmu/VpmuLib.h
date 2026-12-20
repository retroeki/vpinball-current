// license:GPLv3+

#pragma once

// VPMU's libpinmame (libvpmu.so, https://github.com/VPMUnleashed/vpmu) exports the same Pinmame* C API as the
// libpinmame.so libvpinball links for the PinMAME plugin. Linking both would bind every call to whichever library
// the loader saw first, so libvpmu.so is never linked: it is dlopen'd with RTLD_LOCAL the first time a table makes a
// VPMU.Controller, and this plugin calls it through the function table below. Tables that never make one never load it.
//
// The header is VPMU's own (libvpmu/libpinmame.h, from the commit platforms/vpmu/build-android.sh builds). It only
// declares the functions: decltype below names their types without referencing the symbols.

#include "libvpmu/libpinmame.h"

#include <string>

#define VPMU_LIB_FUNCTIONS(X) \
   X(PinmameGetGame) \
   X(PinmameGetGameSourceFile) \
   X(PinmameSetConfig) \
   X(PinmameSetCheat) \
   X(PinmameSetHandleKeyboard) \
   X(PinmameGetHandleKeyboard) \
   X(PinmameSetHandleMechanics) \
   X(PinmameGetHandleMechanics) \
   X(PinmameRun) \
   X(PinmameIsRunning) \
   X(PinmamePause) \
   X(PinmameIsPaused) \
   X(PinmameStop) \
   X(PinmameSetTimeFence) \
   X(PinmameGetSwitch) \
   X(PinmameSetSwitch) \
   X(PinmameGetSolenoidMask) \
   X(PinmameSetSolenoidMask) \
   X(PinmameGetModOutputType) \
   X(PinmameSetModOutputType) \
   X(PinmameGetMech) \
   X(PinmameSetMech) \
   X(PinmameGetDIP) \
   X(PinmameSetDIP) \
   X(PinmameGetSolenoid) \
   X(PinmameGetLamp) \
   X(PinmameGetGI) \
   X(PinmameGetMaxNVRAM) \
   X(PinmameGetNVRAM) \
   X(PinmameGetChangedNVRAM) \
   X(PinmameGetMaxSoundCommands) \
   X(PinmameGetNewSoundCommands) \
   X(PinmameGetMaxLamps) \
   X(PinmameGetChangedLamps) \
   X(PinmameGetMaxLEDs) \
   X(PinmameGetChangedLEDs) \
   X(PinmameGetMaxGIs) \
   X(PinmameGetChangedGIs) \
   X(PinmameGetMaxSolenoids) \
   X(PinmameGetChangedSolenoids) \
   X(PinmameSetDmdMode) \
   X(PinmameSetMsgAPI)

namespace VPMU {

struct VpmuLib
{
#define VPMU_LIB_MEMBER(name) decltype(&::name) name = nullptr;
   VPMU_LIB_FUNCTIONS(VPMU_LIB_MEMBER)
#undef VPMU_LIB_MEMBER
};

extern VpmuLib g_vpmu;

// Loads libvpmu.so once (later calls return the first result). False, with the reason, if it is missing or lacks a function.
bool VpmuLibLoad(std::string& error);
bool VpmuLibLoaded();

}

// Every Pinmame* call in this plugin goes to libvpmu.so. VpmuLib.cpp, which fills the table, defines VPMU_LIB_NO_REDIRECT.
#ifndef VPMU_LIB_NO_REDIRECT
#define PinmameGetGame VPMU::g_vpmu.PinmameGetGame
#define PinmameGetGameSourceFile VPMU::g_vpmu.PinmameGetGameSourceFile
#define PinmameSetConfig VPMU::g_vpmu.PinmameSetConfig
#define PinmameSetCheat VPMU::g_vpmu.PinmameSetCheat
#define PinmameSetHandleKeyboard VPMU::g_vpmu.PinmameSetHandleKeyboard
#define PinmameGetHandleKeyboard VPMU::g_vpmu.PinmameGetHandleKeyboard
#define PinmameSetHandleMechanics VPMU::g_vpmu.PinmameSetHandleMechanics
#define PinmameGetHandleMechanics VPMU::g_vpmu.PinmameGetHandleMechanics
#define PinmameRun VPMU::g_vpmu.PinmameRun
#define PinmameIsRunning VPMU::g_vpmu.PinmameIsRunning
#define PinmamePause VPMU::g_vpmu.PinmamePause
#define PinmameIsPaused VPMU::g_vpmu.PinmameIsPaused
#define PinmameStop VPMU::g_vpmu.PinmameStop
#define PinmameSetTimeFence VPMU::g_vpmu.PinmameSetTimeFence
#define PinmameGetSwitch VPMU::g_vpmu.PinmameGetSwitch
#define PinmameSetSwitch VPMU::g_vpmu.PinmameSetSwitch
#define PinmameGetSolenoidMask VPMU::g_vpmu.PinmameGetSolenoidMask
#define PinmameSetSolenoidMask VPMU::g_vpmu.PinmameSetSolenoidMask
#define PinmameGetModOutputType VPMU::g_vpmu.PinmameGetModOutputType
#define PinmameSetModOutputType VPMU::g_vpmu.PinmameSetModOutputType
#define PinmameGetMech VPMU::g_vpmu.PinmameGetMech
#define PinmameSetMech VPMU::g_vpmu.PinmameSetMech
#define PinmameGetDIP VPMU::g_vpmu.PinmameGetDIP
#define PinmameSetDIP VPMU::g_vpmu.PinmameSetDIP
#define PinmameGetSolenoid VPMU::g_vpmu.PinmameGetSolenoid
#define PinmameGetLamp VPMU::g_vpmu.PinmameGetLamp
#define PinmameGetGI VPMU::g_vpmu.PinmameGetGI
#define PinmameGetMaxNVRAM VPMU::g_vpmu.PinmameGetMaxNVRAM
#define PinmameGetNVRAM VPMU::g_vpmu.PinmameGetNVRAM
#define PinmameGetChangedNVRAM VPMU::g_vpmu.PinmameGetChangedNVRAM
#define PinmameGetMaxSoundCommands VPMU::g_vpmu.PinmameGetMaxSoundCommands
#define PinmameGetNewSoundCommands VPMU::g_vpmu.PinmameGetNewSoundCommands
#define PinmameGetMaxLamps VPMU::g_vpmu.PinmameGetMaxLamps
#define PinmameGetChangedLamps VPMU::g_vpmu.PinmameGetChangedLamps
#define PinmameGetMaxLEDs VPMU::g_vpmu.PinmameGetMaxLEDs
#define PinmameGetChangedLEDs VPMU::g_vpmu.PinmameGetChangedLEDs
#define PinmameGetMaxGIs VPMU::g_vpmu.PinmameGetMaxGIs
#define PinmameGetChangedGIs VPMU::g_vpmu.PinmameGetChangedGIs
#define PinmameGetMaxSolenoids VPMU::g_vpmu.PinmameGetMaxSolenoids
#define PinmameGetChangedSolenoids VPMU::g_vpmu.PinmameGetChangedSolenoids
#define PinmameSetDmdMode VPMU::g_vpmu.PinmameSetDmdMode
#define PinmameSetMsgAPI VPMU::g_vpmu.PinmameSetMsgAPI
#endif
