// license:GPLv3+

// From VPMU's plugin (src/vpx-plugin/SystemScript.cpp, VPMU 1.2.17), reduced to what this VPX needs.

#include "SystemScript.h"

#include "vpmu_system_scripts.h" // written by make/CMakeLists_plugin_VPMU.txt from plugins/vpmu/scripts

#include <algorithm>
#include <cctype>
#include <string_view>

namespace VPMU {

using namespace std::string_literals;
using namespace std::string_view_literals;

static const EmbeddedScripts::Script* Find(const std::string& system)
{
   for (const EmbeddedScripts::Script* s = EmbeddedScripts::scripts; s->system; s++)
      if (system == s->system)
         return s;
   return nullptr;
}

std::string SystemScriptFor(const std::string& sourceFile)
{
   std::string file = sourceFile;
   std::transform(file.begin(), file.end(), file.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   if (file == "spike2.c"sv)
      return "spike2";
   if (file == "cgcpf.c"sv)
      return "cgc";
   return {};
}

std::string SystemScriptContribution(const std::string& system)
{
   const EmbeddedScripts::Script* s = Find(system);
   if (s == nullptr)
      return {};

   // The script goes in as VBScript text that ExecuteGlobal runs, as controller.vbs's LoadVBSFiles runs a system
   // script it reads: a line of it at a time, with its quotes doubled. It is only run when the table has no system
   // script yet: one loaded twice stops VBScript with "Name redefined" (its Consts and Classes)
   std::string out;
   out.reserve(s->size * 2 + 4096);
   out += "' VPMU: "s + s->file + ", built into the plugin, added when the table named its game\n"
      // core.vbs, which a system script loads, has vpmInit. GetRef, as Eval of a name the script does not have yet
      // would make it a variable, and core.vbs's Const of that name then stops VBScript
      "Private Function VPMUHasSystemScript()\n"
      "\tDim r\n"
      "\tOn Error Resume Next\n"
      "\tSet r = GetRef(\"vpmInit\")\n"
      "\tVPMUHasSystemScript = (Err.Number = 0)\n"
      "\tErr.Clear\n"
      "End Function\n"
      "Private Sub VPMUAddSystemScript()\n"
      "\tDim t, c\n"
      "\tOn Error Resume Next\n"
      "\tSet c = Controller\n"
      "\tOn Error Goto 0\n"
      "\tt = \"\"\n";
   const std::string_view text(reinterpret_cast<const char*>(s->data), s->size);
   size_t pos = 0;
   while (pos < text.size())
   {
      size_t end = text.find('\n', pos);
      if (end == std::string_view::npos)
         end = text.size();
      std::string_view line = text.substr(pos, end - pos);
      if (!line.empty() && line.back() == '\r')
         line.remove_suffix(1);
      out += "\tt = t & \"";
      for (const char ch : line)
      {
         if (ch == '"')
            out += "\"\"";
         else
            out += ch;
      }
      out += "\" & vbLf\n";
      pos = end + 1;
   }
   out += "\tExecuteGlobal t\n"
      // core.vbs declares Controller again: VBScript keeps its object, an engine that drops it gets it back
      "\tOn Error Resume Next\n"
      "\tIf Not IsObject(Controller) And IsObject(c) Then Set Controller = c\n"
      // the rest of controller.vbs's LoadVPMALT, which a table that names its game to VPMU does not call: the table's
      // options, then B2S.Server beside VPMU (when the table loaded controller.vbs and B2S is not switched off). Its
      // LoadVPinMAME would make another controller: the table's one is kept
      "\tExecuteGlobal \"Sub LoadVPinMAME(VPMver, VBSfile, VBSver) : End Sub\"\n"
      "\tErr.Clear\n"
      "\tInitializeOptions\n"
      "\tErr.Clear\n"
      "\tLoadController \"VPMALT\", \"\", \"\", 0\n"
      "\tOn Error Goto 0\n"
      "End Sub\n"
      "If Not VPMUHasSystemScript() Then VPMUAddSystemScript\n";
   return out;
}

}
