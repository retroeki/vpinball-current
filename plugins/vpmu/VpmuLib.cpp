// license:GPLv3+

#define VPMU_LIB_NO_REDIRECT
#include "VpmuLib.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace VPMU {

VpmuLib g_vpmu;

static bool s_tried = false;
static bool s_loaded = false;
static std::string s_error;

bool VpmuLibLoaded() { return s_loaded; }

bool VpmuLibLoad(std::string& error)
{
   if (s_tried)
   {
      error = s_error;
      return s_loaded;
   }
   s_tried = true;

#ifdef _WIN32
   HMODULE lib = LoadLibraryA("vpmu64.dll");
   auto sym = [&](const char* name) { return reinterpret_cast<void*>(GetProcAddress(lib, name)); };
   if (lib == nullptr)
   {
      s_error = "vpmu64.dll could not be loaded";
      error = s_error;
      return false;
   }
#else
   // RTLD_LOCAL: its Pinmame* symbols stay out of the global scope, where libpinmame.so's are
   void* lib = dlopen("libvpmu.so", RTLD_NOW | RTLD_LOCAL);
   auto sym = [&](const char* name) { return dlsym(lib, name); };
   if (lib == nullptr)
   {
      const char* why = dlerror();
      s_error = std::string("libvpmu.so could not be loaded: ") + (why ? why : "unknown error");
      error = s_error;
      return false;
   }
#endif

   std::string missing;
#define VPMU_LIB_LOAD(name) \
   g_vpmu.name = reinterpret_cast<decltype(g_vpmu.name)>(sym(#name)); \
   if (g_vpmu.name == nullptr) missing += (missing.empty() ? "" : ", ") + std::string(#name);
   VPMU_LIB_FUNCTIONS(VPMU_LIB_LOAD)
#undef VPMU_LIB_LOAD

   if (!missing.empty())
   {
      // The library stays loaded (an unload could run its static destructors mid-session); nothing calls it
      g_vpmu = VpmuLib();
      s_error = "libvpmu.so lacks " + missing;
      error = s_error;
      return false;
   }
   s_loaded = true;
   return true;
}

}
