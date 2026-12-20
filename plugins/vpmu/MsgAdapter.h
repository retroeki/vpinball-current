// license:GPLv3+

#pragma once

#include "plugins/MsgPlugin.h"

// VPMU's libpinmame speaks VPX 10.9's plugin message protocol: a versioned MsgPluginAPI, message names with a ":1"
// suffix, and 10.9's DisplaySrcId / AudioUpdateMsg layouts. This VPX (10.8.1) has the older ones. The adapter is the
// MsgPluginAPI libvpmu.so is given (PinmameSetMsgAPI): it forwards to this VPX's API and translates the two features
// VPX needs from it:
//   - displays: "GetDisplays:1" / "OnDisplaysChanged:1" become this VPX's GetDisplays / OnDisplaysChanged, each 10.9
//     DisplaySrcId converted (its callContext-based frame getters wrapped in CtlResId-based ones)
//   - audio: "AudioUpdate:1" becomes this VPX's AudioUpdate
// Every other message libvpmu uses is moved to a private namespace, so nothing else in VPX sees (or answers) it.

namespace VPMU {

// The 10.9 API to hand to libvpmu (cast to its MsgPluginAPI*), forwarding to hostApi. Main thread.
void* MsgAdapterCreate(const MsgPluginAPI* hostApi, uint32_t endpointId);
void MsgAdapterDestroy();

// Sound gate: when false, audio updates from libvpmu are dropped (a stream already open is ended)
void MsgAdapterSetSoundEnabled(bool enabled);

}
