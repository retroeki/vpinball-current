// license:GPLv3+
//
// ScriptBall (src/core/versus/ScriptBall.h) against the script engine the app ships. The scripts are cut from how real
// tables count their balls; what must come out is what the table itself would show its player.

#include <cstdio>
#include <cstring>
#include <string>

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "oleauto.h"
#include "activscp.h"

#include "core/versus/ScriptBall.h"

static const GUID CLSID_VBS = { 0xb54f3741, 0x5b07, 0x11cf, { 0xa4, 0xb0, 0x00, 0xaa, 0x00, 0x4a, 0x55, 0xe8 } };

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
   int errors = 0;
};

extern "C" IUnknown *table_host_create_object(const WCHAR *) { return nullptr; } // host_hooks.c: no CreateObject here

static int failed = 0;

struct Script
{
   explicit Script(const char *name, const char *text) : name(name)
   {
      CoCreateInstance(CLSID_VBS, nullptr, CLSCTX_INPROC_SERVER, IID_IActiveScript, (void **)&engine);
      engine->QueryInterface(IID_IActiveScriptParse, (void **)&parse);
      parse->InitNew();
      engine->SetScriptSite(&site);
      Run(text);
      engine->SetScriptState(SCRIPTSTATE_STARTED);
      engine->GetScriptDispatch(nullptr, &disp);
   }
   void Run(const char *text)
   {
      std::basic_string<OLECHAR> w;
      for (; *text; text++)
         w += (OLECHAR)(unsigned char)*text;
      if (FAILED(parse->ParseScriptText(w.c_str(), nullptr, nullptr, nullptr, 0, 0, SCRIPTTEXT_ISVISIBLE, nullptr, nullptr)))
         site.errors++;
   }
   void Shows(const int want, const char *when)
   {
      const int got = ball.Read(disp);
      const bool ok = got == want && site.errors == 0;
      printf("%s %s, %s: %d%s\n", ok ? "ok  " : "FAIL", name, when, got, site.errors ? " (script error)" : "");
      if (!ok)
         failed++;
   }
   const char *name;
   Site site;
   IActiveScript *engine = nullptr;
   IActiveScriptParse *parse = nullptr;
   IDispatch *disp = nullptr;
   ScriptBall ball;
};

int main()
{
   {
      Script s("BallInPlay", "Option Explicit\nDim BallInPlay, Score(4)\nSub NextBall\nBallInPlay=BallInPlay+1\nEnd Sub\n");
      s.Shows(0, "no game yet");
      s.Run("BallInPlay=1");
      s.Shows(1, "first ball");
      s.Run("NextBall");
      s.Run("NextBall");
      s.Shows(3, "third ball");
      s.Run("BallInPlay=0");
      s.Shows(0, "game over");
   }
   for (const char *each : { "Const BallsPerGame = 3\n", "Dim BallsPerGame\nBallsPerGame = 3\n" })
   {
      Script s("BallsRemaining", (std::string("Option Explicit\nDim CurrentPlayer, BallsRemaining(4), Called\nCalled = 0\n") + each
         + "Function Balls\nCalled = Called + 1\nEnd Function\n"
           "Sub NewGame\nDim i\nCurrentPlayer = 1\nFor i = 1 To 4\nBallsRemaining(i) = BallsPerGame\nNext\nEnd Sub\n"
           "Sub EndOfBall\nBallsRemaining(CurrentPlayer) = BallsRemaining(CurrentPlayer) - 1\nEnd Sub\n").c_str());
      s.Shows(0, "no game yet");
      s.Run("NewGame");
      s.Shows(1, "first ball");
      s.Run("EndOfBall");
      s.Shows(2, "second ball");
      s.Run("BallsRemaining(CurrentPlayer) = BallsRemaining(CurrentPlayer) + 1 : EndOfBall");
      s.Shows(2, "second ball again, an extra ball");
      s.Run("CurrentPlayer = 2");
      s.Shows(1, "the second player's first ball");
      s.Run("CurrentPlayer = 1 : EndOfBall");
      s.Shows(3, "third ball");
      s.Run("BallsRemaining(2) = 1 : EndOfBall");
      s.Shows(0, "the first player is through");
      s.Run("CurrentPlayer = 2");
      s.Shows(3, "the second player's third ball");
      s.Run("EndOfBall");
      s.Shows(0, "game over");
      s.Run("NewGame");
      s.Shows(1, "a new game");
      s.Run("EndOfBall");
      s.Shows(2, "its second ball");
      s.Run("If Called <> 0 Then Err.Raise 5");
      s.Shows(2, "none of the script's functions was called");
   }
   {
      Script s("Ball", "Dim Ball, Balls\nBalls = 5\nBall = 1\n");
      s.Shows(1, "first ball");
      s.Run("Ball = Ball + 1");
      s.Shows(2, "second ball");
   }
   {
      Script s("BallInPlay is True", "Dim BallInPlay, CurrentBall\nBallInPlay = True\nCurrentBall = 2\n");
      s.Shows(2, "the other name counts");
   }
   {
      Script s("a function", "Dim Score\nFunction Ball\nScore = 100\nBall = 2\nEnd Function\n");
      s.Shows(0, "not called");
      s.Run("If Score <> 0 Then Err.Raise 5");
      s.Shows(0, "the game is untouched");
   }
   {
      Script s("nothing", "Dim Score\nScore = 5\n");
      for (int i = 0; i < 7; i++)
         s.Shows(0, "not known");
   }
   printf(failed ? "%d FAILED\n" : "all good\n", failed);
   return failed != 0;
}
