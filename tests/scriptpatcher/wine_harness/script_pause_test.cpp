// license:GPLv3+
//
// Pausing a table from the app's thread (lib/src/PlayStateRequest.h), on the script engine the app ships. The script is
// cut from the Godzilla table (SPIKE 2), where opening the menu crashed the app on 2026-12-30: its pause sub calls other
// subs, and so do its timers.
//
//   script_pause_test            the app asks, the game thread runs the script: must stay clean
//   script_pause_test --direct   the app's thread runs the script itself, as before: script errors or a crash

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "oleauto.h"
#include "activscp.h"

#include "PlayStateRequest.h"

static const GUID CLSID_VBS = { 0xb54f3741, 0x5b07, 0x11cf, { 0xa4, 0xb0, 0x00, 0xaa, 0x00, 0x4a, 0x55, 0xe8 } };

static std::atomic<int> errors { 0 };

struct Site final : IActiveScriptSite
{
   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **p) override { *p = this; return S_OK; }
   ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
   ULONG STDMETHODCALLTYPE Release() override { return 1; }
   HRESULT STDMETHODCALLTYPE GetLCID(LCID *) override { return E_NOTIMPL; }
   HRESULT STDMETHODCALLTYPE GetItemInfo(LPCOLESTR, DWORD, IUnknown **, ITypeInfo **) override { return TYPE_E_ELEMENTNOTFOUND; }
   HRESULT STDMETHODCALLTYPE GetDocVersionString(BSTR *) override { return E_NOTIMPL; }
   HRESULT STDMETHODCALLTYPE OnScriptTerminate(const VARIANT *, const EXCEPINFO *) override { return S_OK; }
   HRESULT STDMETHODCALLTYPE OnStateChange(SCRIPTSTATE) override { return S_OK; }
   HRESULT STDMETHODCALLTYPE OnScriptError(IActiveScriptError *) override { errors++; return S_OK; }
   HRESULT STDMETHODCALLTYPE OnEnterScript() override { return S_OK; }
   HRESULT STDMETHODCALLTYPE OnLeaveScript() override { return S_OK; }
};

extern "C" IUnknown *table_host_create_object(const WCHAR *) { return nullptr; } // host_hooks.c: no CreateObject here

static const char *const TABLE = R"(
Class cController
   Private mFence, mPause, mSwitch(200)
   Public Property Let TimeFence(v) : mFence = v : End Property
   Public Property Let Pause(v) : mPause = v : End Property
   Public Property Get Pause : Pause = mPause : End Property
   Public Property Let Switch(n, v) : mSwitch(n) = v : End Property
End Class
Dim Controller, Ticks, Pauses, Resumes
Set Controller = New cController
Ticks = 0 : Pauses = 0 : Resumes = 0
Sub ReleaseInputs
   Dim i
   For Each i In Array(34, 36, 38, 60, 59, 61, 111, 110, 109, 108)
      Controller.Switch(i) = False
   Next
End Sub
Sub Timer1_Timer : Ticks = Ticks + 1 : Controller.TimeFence = Ticks / 1000 : End Sub
Sub Table1_Paused : ReleaseInputs : Controller.Pause = 1 : Pauses = Pauses + 1 : End Sub
Sub Table1_UnPaused : Controller.Pause = 0 : Resumes = Resumes + 1 : End Sub
)";

static IDispatch *table = nullptr;

static HRESULT Fire(const char *const sub, VARIANT *const result = nullptr, const WORD flags = DISPATCH_METHOD)
{
   OLECHAR name[64];
   size_t i = 0;
   for (; sub[i]; i++)
      name[i] = (OLECHAR)(unsigned char)sub[i];
   name[i] = 0;
   LPOLESTR names = name;
   DISPID id;
   DISPPARAMS none = {};
   if (FAILED(table->GetIDsOfNames(IID_NULL, &names, 1, 0, &id)))
      return E_FAIL;
   return table->Invoke(id, IID_NULL, 0, flags, &none, result, nullptr, nullptr);
}

static int Number(const char *const variable)
{
   VARIANT v;
   VariantInit(&v);
   if (FAILED(Fire(variable, &v, DISPATCH_PROPERTYGET)) || FAILED(VariantChangeType(&v, &v, 0, VT_I4)))
      return -1;
   return V_I4(&v);
}

static int failed = 0;
static void Check(const bool ok, const char *const what)
{
   printf("%s %s\n", ok ? "ok  " : "FAIL", what);
   if (!ok)
      failed++;
}

int main(int argc, char **argv)
{
   const bool direct = argc > 1 && !strcmp(argv[1], "--direct");
   setvbuf(stdout, nullptr, _IOLBF, 0); // --direct may not come to its end

   Site site;
   IActiveScript *engine = nullptr;
   IActiveScriptParse *parse = nullptr;
   CoCreateInstance(CLSID_VBS, nullptr, CLSCTX_INPROC_SERVER, IID_IActiveScript, (void **)&engine);
   engine->QueryInterface(IID_IActiveScriptParse, (void **)&parse);
   parse->InitNew();
   engine->SetScriptSite(&site);
   std::basic_string<OLECHAR> text;
   for (const char *c = TABLE; *c; c++)
      text += (OLECHAR)(unsigned char)*c;
   Check(SUCCEEDED(parse->ParseScriptText(text.c_str(), nullptr, nullptr, nullptr, 0, 0, SCRIPTTEXT_ISVISIBLE, nullptr, nullptr)), "the table's script loads");
   engine->SetScriptState(SCRIPTSTATE_STARTED);
   engine->GetScriptDispatch(nullptr, &table);

   PlayStateRequest request;
   bool playing = true; // as Player::SetPlayState: only a change reaches the script
   int pauses = 0, resumes = 0, elsewhere = 0;
   std::thread::id game;
   const auto apply = [&](const bool play)
   {
      if (std::this_thread::get_id() != game)
         elsewhere++;
      if (play == playing)
         return;
      playing = play;
      (play ? resumes : pauses)++;
      Fire(play ? "Table1_UnPaused" : "Table1_Paused");
   };

   std::atomic<bool> over { false }, started { false };
   std::thread gameThread([&]
   {
      game = std::this_thread::get_id();
      while (!over)
      {
         if (!direct)
            request.Take(apply);
         Fire("Timer1_Timer");
         started = true;
      }
      if (!direct)
         request.Take(apply);
   });
   while (!started)
      std::this_thread::yield();

   const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   int asked = 0;
   bool play = true;
   while (std::chrono::steady_clock::now() < end && errors == 0)
   {
      play = !play;
      asked++;
      if (direct)
         Fire(play ? "Table1_UnPaused" : "Table1_Paused");
      else
         request.Ask(play, apply);
      std::this_thread::sleep_for(std::chrono::microseconds(50));
   }
   const bool wanted = play;
   over = true;
   gameThread.join();

   printf("     asked %d times, %d pauses and %d resumes run, %d frames, %d script errors\n", asked, pauses, resumes, Number("Ticks"), errors.load());
   Check(errors == 0, "no script error");
   if (!direct)
   {
      Check(elsewhere == 0, "the script ran on the game thread only");
      Check(pauses > 100 && resumes > 100, "it was paused and resumed while timers ran");
      Check(Number("Pauses") == pauses && Number("Resumes") == resumes, "every one reached the script");
      Check(playing == wanted, "the last one asked for counts");

      // On the game thread itself (iPhone): at once
      game = std::this_thread::get_id();
      request.Take(apply);
      apply(true);
      const int before = pauses;
      request.Ask(false, apply);
      Check(pauses == before + 1 && !playing, "asked on the game thread: done at once");

      // Asked for while the table closes: not for the next table
      std::thread([&] { request.Ask(true, apply); }).join();
      request.Drop();
      request.Take(apply);
      Check(!playing, "asked for a table that closed: dropped");
   }
   printf(failed ? "%d FAILED\n" : "all good\n", failed);
   return failed != 0;
}
