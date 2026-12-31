// license:GPLv3+

#define PINMAME_LIB_NO_REDIRECT
#include "PinmameLib.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

namespace PinMAME {

static PinmameLib MakeMainLib()
{
   PinmameLib lib;
#define PINMAME_LIB_LINKED(name) lib.name = &::Pinmame##name;
   PINMAME_LIB_FUNCTIONS(PINMAME_LIB_LINKED)
   PINMAME_LIB_MAIN_ONLY_FUNCTIONS(PINMAME_LIB_LINKED)
#undef PINMAME_LIB_LINKED
   return lib;
}

static const PinmameLib s_main = MakeMainLib();
static PinmameLib s_spike1;
static bool s_spike1InUse = false;

PinmameLib g_pinmame = MakeMainLib();

const PinmameLib& MainPinmameLib() { return s_main; }

bool IsSpike1LibInUse() { return s_spike1InUse; }

void SetPinmameLib(const PinmameLib& lib)
{
   g_pinmame = lib;
   s_spike1InUse = &lib == &s_spike1;
}

const PinmameLib* Spike1PinmameLib(std::string& error)
{
   static bool tried = false;
   static bool loaded = false;
   static std::string reason;
   if (tried)
   {
      error = reason;
      return loaded ? &s_spike1 : nullptr;
   }
   tried = true;

#ifdef _WIN32
   static const char* const libName = "pinmame_spike1.dll";
   HMODULE lib = LoadLibraryA(libName);
   const auto sym = [&](const char* name) { return reinterpret_cast<void*>(GetProcAddress(lib, name)); };
   if (lib == nullptr)
      reason = std::string(libName) + " could not be loaded";
#else
#if defined(__APPLE__) && TARGET_OS_IPHONE
   // A framework in the app's Frameworks folder, as an iPhone app cannot carry a loose library
   static const char* const libName = "@rpath/pinmame_spike1.framework/pinmame_spike1";
#elif defined(__APPLE__)
   static const char* const libName = "libpinmame_spike1.dylib";
#else
   static const char* const libName = "libpinmame_spike1.so";
#endif
   // RTLD_LOCAL: its Pinmame* symbols stay out of the global scope, where libpinmame's are
   void* lib = dlopen(libName, RTLD_NOW | RTLD_LOCAL);
   const auto sym = [&](const char* name) { return dlsym(lib, name); };
   if (lib == nullptr)
   {
      const char* const why = dlerror();
      reason = std::string(libName) + " could not be loaded: " + (why ? why : "unknown error");
   }
#endif

   if (lib != nullptr)
   {
      std::string missing;
#define PINMAME_LIB_LOAD(name) \
   s_spike1.name = reinterpret_cast<decltype(s_spike1.name)>(sym("Pinmame" #name)); \
   if (s_spike1.name == nullptr) \
      missing += std::string(missing.empty() ? "" : ", ") + "Pinmame" #name;
      PINMAME_LIB_FUNCTIONS(PINMAME_LIB_LOAD)
#undef PINMAME_LIB_LOAD
      s_spike1.GetSpike1Scores = reinterpret_cast<decltype(s_spike1.GetSpike1Scores)>(sym("PinmameGetSpike1Scores"));
      if (missing.empty())
         loaded = true;
      else
         reason = std::string(libName) + " lacks " + missing; // It stays loaded (an unload would run its static destructors), but nothing calls it
   }
   error = reason;
   return loaded ? &s_spike1 : nullptr;
}

}
