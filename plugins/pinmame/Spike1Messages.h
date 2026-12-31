// license:GPLv3+

#pragma once

#include "plugins/MsgPlugin.h"

#include <cstdint>

namespace PinMAME {

// The SPIKE 1 library speaks the plugin messages of VPX 10.9, this host those of 10.8.1. The library gets a message API of
// its own, on which it publishes its displays, lamps, coils, switches and sound, and this publishes them again to the host
// as the linked libpinmame does: same messages, same endpoint, same numbering. So the ScoreView, backglasses, PUP packs,
// DOF, colorization and 'ctrl://PinMAME/display' links work for a SPIKE 1 table as for any other one.

// soundEnabled tells if the table and the player want the sound of the game. Main thread only, as everything below
void Spike1MessagesOpen(const MsgPluginAPI* host, uint32_t endpointId, bool (*soundEnabled)());
void Spike1MessagesClose();

// The API to hand to the library's PinmameSetMsgAPI
MsgPluginAPI* Spike1MessagesApi();

// To be called before the library's PinmameStop: whatever the game queued for the main thread is stale from now on
void Spike1MessagesGameStopping();

}
