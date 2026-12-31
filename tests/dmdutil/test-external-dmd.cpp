// license:GPLv3+
//
// External DMD: every display a game can publish reaches libdmdutil at a size it can hold.
// Runs the real plugin (plugins/dmdutil/DMDUtilPlugin.cpp) against a fake host and a stand-in
// libdmdutil (stub/), one game per case.
//
// Why: a SPIKE 2 game's LCD is 1360x768 in 16-bit colour. It was handed to libdmdutil as it is,
// overflowed its 256x64 buffer and aborted the game (Star Wars, app 1.0.49).
//
//   g++ -std=c++20 -Itests/dmdutil/stub -Iplugins tests/dmdutil/test-external-dmd.cpp -pthread

#include <cstdio>
#include <map>
#include <memory>

#include "../../plugins/dmdutil/DMDUtilPlugin.cpp"

static int fails = 0;
static void Check(const bool ok, const std::string& what)
{
   printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
   if (!ok)
      fails++;
}

// EM score reels: what the host has composited, none unless a case sets it
static std::vector<uint8_t> reelRgba;
static int reelW = 0, reelH = 0;
extern "C" bool GetReelImage(int* width, int* height, uint64_t* version, std::vector<uint8_t>* out)
{
   if (reelRgba.empty())
      return false;
   *width = reelW;
   *height = reelH;
   *version = 1;
   *out = reelRgba;
   return true;
}

// The host: messages by name, settings at their default
static std::map<std::string, unsigned int> msgIds;
static std::map<unsigned int, msgpi_msg_callback> subscribers;
static std::vector<DisplaySrcId> published;

static unsigned int HostGetMsgID(const char* ns, const char* name) { return msgIds.try_emplace(std::string(ns) + '/' + name, (unsigned int)msgIds.size() + 1).first->second; }
static void HostSubscribe(const uint32_t, const unsigned int id, const msgpi_msg_callback cb, void*) { subscribers[id] = cb; }
static void HostUnsubscribe(const unsigned int id, const msgpi_msg_callback) { subscribers.erase(id); }
static void HostRelease(const unsigned int) { }
static void HostBroadcast(const uint32_t, const unsigned int id, void* data)
{
   if (id != HostGetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_GET_SRC_MSG))
      return;
   GetDisplaySrcMsg& msg = *static_cast<GetDisplaySrcMsg*>(data);
   for (const DisplaySrcId& src : published)
   {
      if (msg.count < msg.maxEntryCount)
         msg.entries[msg.count] = src;
      msg.count++;
   }
}
static void HostRegisterSetting(const uint32_t, MsgSettingDef* def)
{
   switch (def->type)
   {
   case MSGPI_SETTING_TYPE_INT: def->intDef.Set(def->intDef.defVal); break;
   case MSGPI_SETTING_TYPE_BOOL: def->boolDef.Set(def->boolDef.defVal); break;
   case MSGPI_SETTING_TYPE_STRING: def->stringDef.Set(def->stringDef.defVal); break;
   default: break;
   }
}
static void Fire(const char* ns, const char* name)
{
   const auto it = subscribers.find(HostGetMsgID(ns, name));
   if (it != subscribers.end())
      it->second(it->first, nullptr, nullptr);
}

// The display of the case. The frame is allocated at its exact size, so that a sanitizer build
// also catches a read past its end.
static const void* framePtr = nullptr;
static DisplayFrame CaseFrame(const CtlResId) { return { 7, framePtr }; }

// A second display of the game, before the one of the case: none unless a case sets it
static std::vector<DisplaySrcId> otherDisplays;

static std::vector<DMDUtil::SentFrame> Play(const unsigned int format, const unsigned int w, const unsigned int h, const void* frame)
{
   DMDUtil::sent.clear();
   published = otherDisplays;
   framePtr = frame;
   if (w > 0)
   {
      DisplaySrcId src = {};
      src.id = { { 5, 0 } };
      src.width = w;
      src.height = h;
      src.frameFormat = format;
      src.GetRenderFrame = &CaseFrame;
      published.push_back(src);
   }
   Fire(CTLPI_NAMESPACE, CTLPI_DISPLAY_ON_SRC_CHG_MSG);
   Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START);
   std::this_thread::sleep_for(std::chrono::milliseconds(250));
   Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END);
   std::lock_guard<std::mutex> lock(DMDUtil::sentMutex);
   return DMDUtil::sent;
}

static bool Is(const DMDUtil::SentFrame& f, const int x, const int y, const int r, const int g, const int b)
{
   const size_t p = ((size_t)y * f.width + x) * 3;
   return p + 2 < f.rgb24.size() && f.rgb24[p] == r && f.rgb24[p + 1] == g && f.rgb24[p + 2] == b;
}

// A picture with a red, green, blue and white quarter, written the way each format stores it
static std::unique_ptr<uint16_t[]> Quarters565(const int w, const int h)
{
   auto px = std::make_unique<uint16_t[]>((size_t)w * h);
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
         px[(size_t)y * w + x] = y < h / 2 ? (x < w / 2 ? 0xF800 : 0x07E0) : (x < w / 2 ? 0x001F : 0xFFFF);
   return px;
}
static std::unique_ptr<uint8_t[]> Quarters888(const int w, const int h)
{
   auto px = std::make_unique<uint8_t[]>((size_t)w * h * 3);
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
      {
         uint8_t* const d = &px[((size_t)y * w + x) * 3];
         const bool top = y < h / 2, left = x < w / 2;
         d[0] = (top && left) || (!top && !left) ? 255 : 0;
         d[1] = !left ? 255 : 0;
         d[2] = !top ? 255 : 0;
      }
   return px;
}

// One frame, 256x64, the whole picture between the columns x0 and x1, black on both sides
static void CheckFitted(const std::string& name, const std::vector<DMDUtil::SentFrame>& s, const int x0, const int x1)
{
   Check(s.size() == 1, name + ": one frame sent (" + std::to_string(s.size()) + ')');
   if (s.empty())
      return;
   const DMDUtil::SentFrame& f = s[0];
   Check(!f.overflow, name + ": fits libdmdutil's buffer (" + std::to_string(f.width) + 'x' + std::to_string(f.height) + ", " + std::to_string(f.bits) + " bit)");
   Check(f.bits == 24 && f.width == 256 && f.height == 64, name + ": sent as 256x64 in 24 bit");
   if (f.rgb24.size() != 256 * 64 * 3)
   {
      Check(false, name + ": has a picture");
      return;
   }
   Check(Is(f, x0, 0, 255, 0, 0) && Is(f, x1, 0, 0, 255, 0) && Is(f, x0, 63, 0, 0, 255) && Is(f, x1, 63, 255, 255, 255), name + ": all four corners of the picture, in place");
   bool bars = true;
   for (int y = 0; y < 64; y++)
      for (int x = 0; x < 256; x++)
         if ((x < x0 || x > x1) && !Is(f, x, y, 0, 0, 0))
            bars = false;
   Check(bars, name + ": black beside the picture");
}

int main()
{
   const MsgPluginAPI api = { .GetMsgID = HostGetMsgID,
      .SubscribeMsg = HostSubscribe,
      .UnsubscribeMsg = HostUnsubscribe,
      .BroadcastMsg = HostBroadcast,
      .ReleaseMsgID = HostRelease,
      .RegisterSetting = HostRegisterSetting };
   DMDUtilPluginLoad(1, &api);

   // SPIKE 2: 1360 * 64 / 768 = 113 columns, centred in 256: 71 to 183
   CheckFitted("SPIKE 2 LCD 1360x768, 16 bit", Play(CTLPI_DISPLAY_FORMAT_SRGB565, 1360, 768, Quarters565(1360, 768).get()), 71, 183);
   // 16:9 = 113 columns too: the Spooky (1280x720) and American Pinball (640x360) LCDs
   CheckFitted("LCD 1280x720, 24 bit", Play(CTLPI_DISPLAY_FORMAT_SRGB888, 1280, 720, Quarters888(1280, 720).get()), 71, 183);
   CheckFitted("LCD 640x360, 16 bit", Play(CTLPI_DISPLAY_FORMAT_SRGB565, 640, 360, Quarters565(640, 360).get()), 71, 183);
   // James Bond 60th: 800x480 = 106 columns: 75 to 180
   CheckFitted("LCD 800x480, 16 bit", Play(CTLPI_DISPLAY_FORMAT_SRGB565, 800, 480, Quarters565(800, 480).get()), 75, 180);

   {
      // A large monochrome display: full brightness is the plugin's amber (255, 140, 0)
      std::vector<float> lum(512 * 128, 1.f);
      const auto s = Play(CTLPI_DISPLAY_FORMAT_LUM32F, 512, 128, lum.data());
      Check(s.size() == 1 && !s[0].overflow && s[0].width == 256 && s[0].height == 64 && Is(s[0], 0, 0, 255, 140, 0) && Is(s[0], 255, 63, 255, 140, 0), "monochrome 512x128: 256x64, amber, edge to edge");
   }
   {
      // A display with no picture yet
      const auto s = Play(CTLPI_DISPLAY_FORMAT_SRGB565, 1360, 768, nullptr);
      bool ok = true;
      for (const auto& f : s)
         ok = ok && !f.overflow;
      Check(ok, "LCD without a picture yet: nothing sent, no crash");
   }

   // Displays that fit go out exactly as before
   {
      auto px = Quarters565(256, 64);
      const auto s = Play(CTLPI_DISPLAY_FORMAT_SRGB565, 256, 64, px.get());
      Check(s.size() == 1 && s[0].bits == 16 && s[0].width == 256 && s[0].height == 64 && s[0].rgb16 == std::vector<uint16_t>(px.get(), px.get() + 256 * 64), "Serum colour 256x64: unchanged, 16 bit");
   }
   {
      auto px = Quarters888(128, 32);
      const auto s = Play(CTLPI_DISPLAY_FORMAT_SRGB888, 128, 32, px.get());
      Check(s.size() == 1 && s[0].bits == 24 && s[0].width == 128 && s[0].height == 32 && s[0].rgb24 == std::vector<uint8_t>(px.get(), px.get() + 128 * 32 * 3), "colour DMD 128x32: unchanged");
   }
   {
      std::vector<float> lum(128 * 32, 1.f);
      const auto s = Play(CTLPI_DISPLAY_FORMAT_LUM32F, 128, 32, lum.data());
      Check(s.size() == 1 && s[0].width == 128 && s[0].height == 32 && Is(s[0], 0, 0, 255, 140, 0) && Is(s[0], 127, 31, 255, 140, 0), "monochrome DMD 128x32: unchanged");
   }
   {
      // SPIKE 1 (Ghostbusters): a small LCD on the playfield, in colour and wider than the DMD, which has the scores
      static const std::vector<uint8_t> lcdPixels(160 * 128 * 3, 77);
      DisplaySrcId lcd = {};
      lcd.id = { { 5, 1 } };
      lcd.width = 160;
      lcd.height = 128;
      lcd.hardware = CTLPI_DISPLAY_HARDWARE_LCD_DISPLAY;
      lcd.frameFormat = CTLPI_DISPLAY_FORMAT_SRGB888;
      lcd.GetRenderFrame = [](const CtlResId) -> DisplayFrame { return { 3, lcdPixels.data() }; };
      otherDisplays = { lcd };
      std::vector<float> lum(128 * 32, 1.f);
      auto s = Play(CTLPI_DISPLAY_FORMAT_LUM32F, 128, 32, lum.data());
      Check(s.size() == 1 && s[0].width == 128 && s[0].height == 32 && Is(s[0], 0, 0, 255, 140, 0), "SPIKE 1, a DMD and an LCD: the DMD is sent");
      s = Play(0, 0, 0, nullptr);
      Check(s.size() == 1 && Is(s[0], s[0].width / 2, 0, 77, 77, 77), "an LCD alone is sent");
      otherDisplays.clear();
   }
   {
      // Score reels, 1000x100, white: 256x25 as before
      reelW = 1000;
      reelH = 100;
      reelRgba.assign((size_t)reelW * reelH * 4, 255);
      const auto s = Play(0, 0, 0, nullptr);
      Check(s.size() == 1 && s[0].width == 256 && s[0].height == 25 && Is(s[0], 0, 0, 255, 255, 255) && Is(s[0], 255, 24, 255, 255, 255), "score reels 1000x100: 256x25 as before");
      reelRgba.clear();
   }

   // A dmdserver that does not answer: the connect lasts about two minutes. Quitting must not wait for it, because the
   // table's game is stopped, and saves, only after this plugin has let go (SPIKE 2 settings were lost that way).
   {
      using clock = std::chrono::steady_clock;
      const auto ms = [](const clock::time_point since) { return (int)std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - since).count(); };
      const auto answer = [](const bool yes) { { std::lock_guard<std::mutex> lock(DMDUtil::answerMutex); DMDUtil::answers = yes; } DMDUtil::answerChanged.notify_all(); };
      const auto until = [](const auto& what) { for (int i = 0; i < 300 && !what(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10)); return what(); };

      Check(DMDUtil::alive == 0, "every display of the games so far was let go");
      answer(false);
      std::thread late([&] { std::this_thread::sleep_for(std::chrono::milliseconds(2500)); answer(true); });
      Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START);
      Check(until([] { return DMDUtil::waiting == 1; }), "no answer: the game plays while the connect waits");
      const auto quit = clock::now();
      Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END);
      const int took = ms(quit);
      Check(took < 200, "no answer: quitting does not wait for it (" + std::to_string(took) + " ms)");

      // The next table starts while the first connect still waits; both get their answer during its game
      auto px = Quarters565(256, 64);
      framePtr = px.get();
      DMDUtil::sent.clear();
      published.clear();
      DisplaySrcId src = {};
      src.id = { { 5, 0 } };
      src.width = 256;
      src.height = 64;
      src.frameFormat = CTLPI_DISPLAY_FORMAT_SRGB565;
      src.GetRenderFrame = &CaseFrame;
      published.push_back(src);
      Fire(CTLPI_NAMESPACE, CTLPI_DISPLAY_ON_SRC_CHG_MSG);
      Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START);
      late.join();
      Check(until([] { std::lock_guard<std::mutex> lock(DMDUtil::sentMutex); return DMDUtil::sent.size() == 1; }), "the next game's picture goes out, once");
      Check(until([] { return DMDUtil::alive == 1; }), "the first game's display is let go when its answer comes");
      Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END);
      Check(DMDUtil::alive == 0, "and the next game's when that one ends");

      // The plugin is unloaded while a connect waits
      answer(false);
      Fire(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START);
      until([] { return DMDUtil::waiting == 1; });
      std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(1000)); answer(true); });
      const auto unload = clock::now();
      DMDUtilPluginUnload();
      const int unloaded = ms(unload);
      Check(unloaded < 200, "unloading does not wait for it either (" + std::to_string(unloaded) + " ms)");
      later.join();
      Check(until([] { return DMDUtil::alive == 0; }), "its display is let go afterwards");
   }
   printf(fails == 0 ? "ALL PASS\n" : "%d FAILED\n", fails);
   return fails == 0 ? 0 : 1;
}
