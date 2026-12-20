// license:GPLv3+

#pragma once

#include <string>

namespace VPMU {

// From VPMU's plugin (src/vpx-plugin/SystemScript.h), reduced to what this VPX needs.

// The system script a game needs from VPMU ("spike2" for Stern SPIKE 2, "cgc" for Chicago Gaming's Pulp Fiction), by
// the file that defines the game's driver (PinmameGetGameSourceFile, as "spike2.c"). "" for every other game.
std::string SystemScriptFor(const std::string& sourceFile);

// The script the plugin has VPX run (RunScript) when the table names its game: the system's script (built into the
// plugin from plugins/vpmu/scripts), then the rest of controller.vbs's LoadVPMALT (the table's options, B2S.Server
// beside VPMU), keeping the controller the table made. A table that already loaded a system script is left as it
// is. "" if the plugin has no script for the system.
std::string SystemScriptContribution(const std::string& system);

}
