// license:GPLv3+
//
// SPIKE 1 games run from a second PinMAME library (plugins/pinmame/PinmameLib.h), every other game from libpinmame.
// Runs the real plugin, the real message manager and the real display choice (ResURIResolver) with both libraries: a game of
// libpinmame, then a SPIKE 1 game (played: coin, start, flippers), then libpinmame's again, as three tables in one process.
//
// Needs the two libraries built for this PC and a folder with the ROMs, so it is not part of run_host_tests.sh:
//   LD_LIBRARY_PATH=<both> test-spike1 <pinmame folder with roms/ and nvram/> <a game of libpinmame> <a SPIKE 1 game> [picture folder]

#include "../../plugins/pinmame/PinMAMEPlugin.cpp"
#include "../../plugins/plugins/MsgPluginManager.h"
#include "../../plugins/plugins/ResURIResolver.h"

#include <cmath>
#include <map>
#include <set>

static int fails = 0;
static void Check(const bool ok, const string& what)
{
   printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
   fflush(stdout);
   if (!ok)
      fails++;
}

static string pinmameFolder, pictureFolder, lastScriptError;

///////////////////////////////////////////////////////////////////////////////////////////////////
// The host

static const ScriptClassDef* controllerClass = nullptr;
static ScriptablePluginAPI hostScriptApi = {
   [](ScriptClassDef*) { },
   [](const char*, const char*) { },
   [](ScriptArrayDef*) { },
   []() { },
   [](unsigned int, const char* message) { lastScriptError = message; },
   [](const char* name, const ScriptClassDef* def) { if (string(name) == "VPinMAME.Controller") controllerClass = def; },
   [](const char*) -> ScriptClassDef* { return nullptr; },
};

static const MsgPluginAPI* host = nullptr;
static uint32_t hostId = 0;
static std::thread::id mainThread;
static vector<string> events; // Game start and end, displays, in the order the host heard of them
static long audioFrames = 0;
static int audioPeak = 0, audioEnds = 0;
static double audioRate = 0.;
static vector<DisplaySrcId> displays;
static vector<DevSrcId> devices;
static vector<InputSrcId> inputs;
static bool wrongThread = false;

template <class Msg, class T> static vector<T> Get(const char* name)
{
   const unsigned int id = host->GetMsgID(CTLPI_NAMESPACE, name);
   Msg msg = { 0, 0, nullptr };
   host->BroadcastMsg(hostId, id, &msg);
   vector<T> list(msg.count);
   msg = { msg.count, 0, list.data() };
   host->BroadcastMsg(hostId, id, &msg);
   host->ReleaseMsgID(id);
   return list;
}

static void Subscribe(const char* name, const msgpi_msg_callback callback) { host->SubscribeMsg(hostId, host->GetMsgID(CTLPI_NAMESPACE, name), callback, nullptr); }

static void HostLoad(const uint32_t id, const MsgPluginAPI* api)
{
   host = api;
   hostId = id;
   host->SubscribeMsg(hostId, host->GetMsgID(SCRIPTPI_NAMESPACE, SCRIPTPI_MSG_GET_API), [](const unsigned int, void*, void* data) { *static_cast<ScriptablePluginAPI**>(data) = &hostScriptApi; }, nullptr);
   Subscribe(CTLPI_EVT_ON_GAME_START, [](const unsigned int, void*, void* data) { events.push_back("start "s + static_cast<CtlOnGameStartMsg*>(data)->gameId); });
   Subscribe(CTLPI_EVT_ON_GAME_END, [](const unsigned int, void*, void*) { events.push_back("end"); });
   Subscribe(CTLPI_DISPLAY_ON_SRC_CHG_MSG,
      [](const unsigned int, void*, void*)
      {
         wrongThread |= std::this_thread::get_id() != mainThread;
         displays = Get<GetDisplaySrcMsg, DisplaySrcId>(CTLPI_DISPLAY_GET_SRC_MSG);
         events.push_back("displays " + std::to_string(displays.size()));
      });
   Subscribe(CTLPI_DEVICE_ON_SRC_CHG_MSG, [](const unsigned int, void*, void*) { devices = Get<GetDevSrcMsg, DevSrcId>(CTLPI_DEVICE_GET_SRC_MSG); });
   Subscribe(CTLPI_INPUT_ON_SRC_CHG_MSG, [](const unsigned int, void*, void*) { inputs = Get<GetInputSrcMsg, InputSrcId>(CTLPI_INPUT_GET_SRC_MSG); });
   Subscribe(CTLPI_AUDIO_ON_UPDATE_MSG,
      [](const unsigned int, void*, void* data)
      {
         const AudioUpdateMsg& msg = *static_cast<AudioUpdateMsg*>(data);
         wrongThread |= std::this_thread::get_id() != mainThread;
         if (msg.buffer == nullptr)
         {
            audioEnds++;
            return;
         }
         const int channels = msg.type == CTLPI_AUDIO_SRC_BACKGLASS_MONO ? 1 : 2;
         audioRate = msg.sampleRate;
         if (msg.format == CTLPI_AUDIO_FORMAT_SAMPLE_INT16)
         {
            audioFrames += msg.bufferSize / 2 / channels;
            for (unsigned int i = 0; i < msg.bufferSize / 2; i++)
               audioPeak = std::max(audioPeak, std::abs(static_cast<int>(reinterpret_cast<const int16_t*>(msg.buffer)[i])));
         }
         else
         {
            audioFrames += msg.bufferSize / 4 / channels;
            for (unsigned int i = 0; i < msg.bufferSize / 4; i++)
               audioPeak = std::max(audioPeak, static_cast<int>(std::abs(reinterpret_cast<const float*>(msg.buffer)[i]) * 32767.f));
         }
      });
}
static void HostUnload() { }

///////////////////////////////////////////////////////////////////////////////////////////////////

static vector<uint8_t> ToRGB(const DisplaySrcId& src, const DisplayFrame& frame)
{
   vector<uint8_t> rgb;
   const size_t n = static_cast<size_t>(src.width) * src.height;
   if (src.frameFormat == CTLPI_DISPLAY_FORMAT_SRGB888)
      rgb.assign(static_cast<const uint8_t*>(frame.frame), static_cast<const uint8_t*>(frame.frame) + n * 3);
   else if (src.frameFormat == CTLPI_DISPLAY_FORMAT_LUM32F)
      for (size_t i = 0; i < n; i++)
      {
         const uint8_t v = static_cast<uint8_t>(std::min(1.f, static_cast<const float*>(frame.frame)[i]) * 255.f);
         rgb.insert(rgb.end(), { v, static_cast<uint8_t>(v / 2), 0 });
      }
   return rgb;
}

static void SavePicture(const string& name, const DisplaySrcId& src)
{
   if (pictureFolder.empty())
      return;
   const vector<uint8_t> rgb = ToRGB(src, src.GetRenderFrame(src.id));
   FILE* const f = fopen((pictureFolder + '/' + name + ".ppm").c_str(), "wb");
   fprintf(f, "P6\n%u %u\n255\n", src.width, src.height);
   fwrite(rgb.data(), 1, rgb.size(), f);
   fclose(f);
}

struct Seen
{
   std::set<int> solenoids, lamps, deviceGroups;
   std::set<unsigned int> frames;
   std::map<uint32_t, bool> lit; // Display by resId
};

// The game loop of the host: script polls, then the messages of the emulation. A second thread reads the states, as Serum, PUP and the renderer do
static double Play(Controller* c, const double seconds, Seen& seen, const std::function<bool()>& until = nullptr)
{
   const auto start = std::chrono::steady_clock::now();
   const auto elapsed = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
   while (elapsed() < seconds && !(until && until()))
   {
      for (const auto& s : c->GetChangedSolenoids())
         seen.solenoids.insert(s.solNo);
      for (const auto& l : c->GetChangedLamps())
         seen.lamps.insert(l.lampNo);
      MsgPI::MsgPluginManager::GetInstance().ProcessAsyncCallbacks();
      for (const DisplaySrcId& src : displays)
      {
         const DisplayFrame frame = src.GetRenderFrame(src.id);
         if (src.id.resId == 0)
            seen.frames.insert(frame.frameId);
         if (!seen.lit[src.id.resId])
            for (const uint8_t v : ToRGB(src, frame))
               if (v > 40)
               {
                  seen.lit[src.id.resId] = true;
                  break;
               }
      }
      for (const DevSrcId& dev : devices)
         for (unsigned int i = 0; i < dev.nDevices; i++)
            if (dev.deviceDefs[i].groupId != 0 && dev.GetFloatState(i) > 0.f)
               seen.deviceGroups.insert(dev.deviceDefs[i].groupId);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
   }
   return elapsed();
}

static void Reset()
{
   events.clear();
   audioFrames = audioPeak = audioEnds = 0;
   lastScriptError.clear();
}

static string Join(const vector<string>& list)
{
   string s;
   for (const string& e : list)
      s += (s.empty() ? "" : ", ") + e;
   return s;
}

// What a table script does before it runs its game
static Controller* StartTable(const string& game)
{
   Reset();
   Controller* const c = static_cast<Controller*>(controllerClass->CreateObject());
   c->SetSolMask(0, 0x0F0F0F0F); // Before the game's name: has to survive a change of library
   c->SetGameName(game);
   Check(lastScriptError.empty(), game + ": found (" + lastScriptError + ')');
   Check(c->GetSolMask(0) == 0x0F0F0F0F, game + ": what the script set before the game's name is kept");
   c->SetSolMask(0, 0xFFFFFFFF);
   c->SetHandleKeyboard(false);
   c->SetSolMask(2, 2);
   c->Run();
   Check(c->GetRunning(), game + ": runs");
   return c;
}

// The scores and the ball in play, as a match against another player asks for them (VersusLink::ReadGameScores)
static PinMAMEScores AskScores()
{
   PinMAMEScores q {};
   const unsigned int id = host->GetMsgID("VPINBALL", "GET_SCORES");
   host->BroadcastMsg(hostId, id, &q);
   host->ReleaseMsgID(id);
   return q;
}

static void PlayMainGame(ResURIResolver& resolver, const string& game, const string& tag)
{
   printf("---- %s, %s\n", tag.c_str(), game.c_str());
   Controller* const c = StartTable(game);
   Check(!IsSpike1LibInUse(), game + ": libpinmame has it");
   Check(AskScores().count == 0, game + ": no scores to ask for, as the app reads its memory");
   Seen seen;
   Play(c, 6., seen);
   Check(!events.empty() && events.back() != "end" && std::find(events.begin(), events.end(), "start " + game) != events.end(), game + ": game start sent (" + Join(events) + ')');
   Check(seen.frames.size() > 5 && seen.lit[0], game + ": its display moves (" + std::to_string(seen.frames.size()) + " frames)");
   const auto state = resolver.GetDisplayState("ctrl://default/display");
   Check(state.source != nullptr && state.source->width == 128, game + ": score display");
   Check(audioFrames > 4 * audioRate, game + ": sound");
   c->Stop();
   Check(events.back() != "displays 1" && displays.empty(), game + ": displays gone after the stop (" + Join(events) + ')');
   c->Release();
}

// A whole game of Ghostbusters after its start, with the balls that the trough gives and gets back. What the display shows was
// compared by eye with these numbers (2026-12-31): the same score and the same ball at each step
static void PlayToTheEnd(Controller* c, const string& game, Seen& seen)
{
   int trough = 6, last = 1;
   bool coil = false;
   double lane = 0.; // how long the ball still lies in the shooter lane
   vector<int> order { 1 };
   int64_t score = 0;
   bool rises = true;
   const auto fill = [&]() { for (int i = 0; i < 6; i++) c->SetSwitch(20 - i, i < trough); };
   const auto step = [&](double secs)
   {
      for (; secs > 0.; secs -= 0.02)
      {
         Play(c, 0.02, seen);
         const bool on = c->GetSolenoid(1) != 0;
         if (on && !coil && trough > 0)
         {
            trough--;
            fill();
            c->SetSwitch(21, true);
            Play(c, 0.03, seen);
            c->SetSwitch(21, false);
            c->SetSwitch(23, true);
            lane = 1.;
         }
         coil = on;
         if (lane > 0. && (lane -= 0.02) <= 0.)
            c->SetSwitch(23, false);
         const PinMAMEScores q = AskScores();
         rises &= q.scores[0] >= score;
         score = q.scores[0];
         if (q.ball != last)
            order.push_back(last = q.ball);
      }
   };
   trough = 5; // The first ball was served by the start
   fill();
   const auto t0 = std::chrono::steady_clock::now();
   while (last != 0 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(110))
   {
      for (const int sw : { 7, 8, 2, 4, 52, 57, 7, 58, 8, 31 })
      {
         c->SetSwitch(sw, true);
         step(0.08);
         c->SetSwitch(sw, false);
         step(0.12);
      }
      if (trough < 6 && lane <= 0.)
      {
         trough = 6;
         fill();
      }
      step(5.);
   }
   string balls;
   for (const int b : order)
      balls += ' ' + std::to_string(b);
   Check(order == vector<int> { 1, 2, 3, 0 }, game + ": balls 1, 2, 3, then none (" + balls + " )");
   Check(rises && score > 100000, game + ": the score rises to the end (" + std::to_string(score) + ')');
   step(2.);
   Check(AskScores().ball == 0 && AskScores().scores[0] == score, game + ": after the game no ball, and the score stays");
}

static void PlaySpike1Game(ResURIResolver& resolver, const string& game)
{
   printf("---- SPIKE 1, %s\n", game.c_str());
   Controller* const c = StartTable(game);
   Check(IsSpike1LibInUse(), game + ": the SPIKE 1 library has it");
   Check(c->GetHandleMechanics() == 0xFF, game + ": default of the mechs kept");
   Game* const info = c->GetGames(game);
   Check(info != nullptr && !info->GetDescription().empty(), game + ": Games(name) knows it: " + (info ? info->GetDescription() : ""s));
   if (info)
      info->Release();
   c->SetSwitch(116, true); // Coin door closed
   for (int sw = 15; sw <= 20; sw++)
      c->SetSwitch(sw, true); // Balls in the trough
   for (int sw = 28; sw <= 30; sw++)
      c->SetSwitch(sw, true);

   Seen seen;
   const double wait = Play(c, 60., seen, [&]() { return seen.frames.size() > 5 && seen.lit[0] && seen.lit[1]; });
   Check(events == vector<string> { "displays 2", "start " + game }, game + ": displays, then game start, as libpinmame sends them (" + Join(events) + ')');
   Check(displays.size() == 2 && displays[0].width == 128 && displays[0].height == 32 && displays[1].width == 160 && displays[1].height == 128, game + ": a DMD and the small LCD");
   if (displays.size() == 2)
   {
      Check((displays[0].hardware & CTLPI_DISPLAY_HARDWARE_FAMILY_MASK) != CTLPI_DISPLAY_HARDWARE_LCD_DISPLAY
            && (displays[1].hardware & CTLPI_DISPLAY_HARDWARE_FAMILY_MASK) == CTLPI_DISPLAY_HARDWARE_LCD_DISPLAY
            && displays[1].frameFormat == CTLPI_DISPLAY_FORMAT_SRGB888,
         game + ": the LCD is marked as one, in a format of this host");
      SavePicture("dmd-attract", displays[0]);
      SavePicture("lcd-attract", displays[1]);
   }
   auto state = resolver.GetDisplayState("ctrl://default/display");
   Check(state.source != nullptr && state.source->width == 128 && state.source->height == 32, game + ": the DMD shows the scores");
   state = resolver.GetDisplayState("ctrl://PinMAME/display?id=1");
   Check(state.source != nullptr && state.source->width == 160, game + ": a flasher can show the LCD");
   Check(c->GetRawDmdWidth() == 128 && c->GetRawDmdHeight() == 32, game + ": RawDmd is the DMD");
   Check(seen.lit[0], game + ": the DMD shows a picture (" + std::to_string(seen.frames.size()) + " frames in " + std::to_string(wait) + " s)");
   Check(seen.lit[1], game + ": the LCD shows a picture");

   Check(AskScores().count == 4 && AskScores().ball == 0, game + ": before a game four scores (the first " + std::to_string(AskScores().scores[0]) + ", from the last game) and no ball");

   // Coins, start, plunge, flippers
   const auto press = [&](const int sw, const double hold = 0.1) { c->SetSwitch(sw, true); Play(c, hold, seen); c->SetSwitch(sw, false); Play(c, 0.4, seen); };
   for (int i = 0; i < 4; i++)
      press(81);
   Play(c, 1., seen);
   if (!displays.empty())
      SavePicture("dmd-credits", displays[0]);
   audioPeak = 0;
   const long framesBefore = audioFrames;
   const auto t0 = std::chrono::steady_clock::now();
   press(78);
   Play(c, 5., seen);
   for (int i = 0; i < 4; i++)
   {
      press(9);
      press(10);
   }
   if (displays.size() == 2)
   {
      SavePicture("dmd-game", displays[0]);
      SavePicture("lcd-game", displays[1]);
   }
   const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
   const double speed = static_cast<double>(audioFrames - framesBefore) / audioRate / elapsed;
   Check(speed > 0.95 && speed < 1.05, game + ": sound at its speed (" + std::to_string(speed) + "x, " + std::to_string(static_cast<int>(audioRate)) + " Hz)");
   Check(audioPeak > 1000, game + ": sound is heard (peak " + std::to_string(audioPeak) + ')');
   string sols;
   for (const int s : seen.solenoids)
      sols += ' ' + std::to_string(s);
   Check(seen.solenoids.contains(1) && seen.solenoids.contains(33), game + ": serves a ball, coils" + sols);
   Check(seen.lamps.size() > 100, game + ": " + std::to_string(seen.lamps.size()) + " lamps moved");

   Check(AskScores().ball == 1, game + ": started, ball " + std::to_string(AskScores().ball));

   // Backglasses, PUP and DOF read the devices
   Check(devices.size() == 1 && inputs.size() == 1, game + ": one block of devices, one of inputs");
   if (devices.size() == 1)
   {
      const DevSrcId& dev = devices[0];
      std::map<int, int> perGroup;
      bool numbered = true;
      for (unsigned int i = 0; i < dev.nDevices; i++)
      {
         perGroup[dev.deviceDefs[i].groupId]++;
         if (dev.deviceDefs[i].groupId == 0x0001)
            numbered &= dev.deviceDefs[i].deviceId == i + 1;
      }
      string groups;
      for (const auto& [group, n] : perGroup)
         groups += ' ' + std::to_string(group) + 'x' + std::to_string(n);
      Check(numbered && perGroup[0x0001] > 20 && perGroup[0x0200] > 100, game + ": devices numbered as libpinmame does (group x count:" + groups + ')');
      Check(seen.deviceGroups.contains(0x0001) && seen.deviceGroups.contains(0x0200) && seen.deviceGroups.contains(0x0010), game + ": coils, lamps and game on read as devices");
   }
   if (inputs.size() == 1)
   {
      bool found = false;
      for (unsigned int i = 0; i < inputs[0].nInputs; i++)
         if (inputs[0].inputDefs[i].groupId == 0x0001 && inputs[0].inputDefs[i].deviceId == 40)
         {
            found = true;
            inputs[0].SetInputState(i, 1);
            const bool on = c->GetSwitch(40) && inputs[0].GetInputState(i) == 1;
            inputs[0].SetInputState(i, 0);
            Check(on && !c->GetSwitch(40), game + ": a switch set as an input reaches the game");
         }
      Check(found, game + ": switches published");
   }
   Check(seen.frames.size() > 50, game + ": the DMD is animated (" + std::to_string(seen.frames.size()) + " frames)");

   // The table asks for silence
   SetRuntimeSoundEnabled(false);
   Play(c, 0.3, seen);
   const long muted = audioFrames;
   Play(c, 1., seen);
   Check(audioFrames == muted, game + ": silent when the table asks for it");
   SetRuntimeSoundEnabled(true);
   Play(c, 0.5, seen);

   if (game.starts_with("gbust"))
      PlayToTheEnd(c, game, seen);

   // Stop while other threads read the states
   std::atomic<bool> reading { true };
   const vector<DisplaySrcId> oldDisplays = displays;
   const vector<DevSrcId> oldDevices = devices;
   std::thread reader([&]()
      {
         unsigned int sum = 0;
         while (reading)
         {
            for (const DisplaySrcId& src : oldDisplays)
            {
               for (const uint8_t v : ToRGB(src, src.GetRenderFrame(src.id)))
                  sum += v;
               if (src.GetIdentifyFrame)
                  sum += static_cast<const uint8_t*>(src.GetIdentifyFrame(src.id).frame)[0];
            }
            for (const DevSrcId& dev : oldDevices)
               for (unsigned int i = 0; i < dev.nDevices; i++)
                  sum += dev.GetByteState(i);
         }
         printf("(read while stopping: %u)\n", sum);
      });
   std::this_thread::sleep_for(std::chrono::milliseconds(200));
   Reset();
   c->Stop();
   std::this_thread::sleep_for(std::chrono::milliseconds(200));
   reading = false;
   reader.join();
   Check(events.size() >= 2 && events[0] == "end" && displays.empty() && devices.empty() && inputs.empty(), game + ": game end first, then nothing left published (" + Join(events) + ')');
   Check(audioEnds == 1, game + ": the sound stream is ended");
   const size_t nEvents = events.size();
   const long after = audioFrames;
   MsgPI::MsgPluginManager::GetInstance().ProcessAsyncCallbacks();
   Check(events.size() == nEvents && audioFrames == after, game + ": what the stopped game had queued is dropped");
   Check(std::filesystem::exists(pinmameFolder + "/nvram/" + game + ".nv"), game + ": NVRAM saved");

   // The same table again (Stop, then Run in one script), stopped before the main thread hears of its start
   Reset();
   c->Run();
   Check(c->GetRunning(), game + ": runs a second time");
   c->Stop();
   MsgPI::MsgPluginManager::GetInstance().ProcessAsyncCallbacks();
   Check(events.empty() && displays.empty(), game + ": a start nobody heard of is not announced after the stop (" + Join(events) + ')');
   c->Run();
   Play(c, 2., seen);
   Check(events == vector<string> { "displays 2", "start " + game } && displays.size() == 2, game + ": a third time, announced (" + Join(events) + ')');
   Check(!c->GetNVRAM().empty(), game + ": NVRAM of the previous run, " + std::to_string(c->GetNVRAM().size()) + " bytes"); // A SPIKE 1 game only writes it as it stops

   // The table closes without stopping its game: the host asks for it. By then the game has queued sound for the main thread,
   // which only gets to it in the next table's game loop
   std::this_thread::sleep_for(std::chrono::milliseconds(300));
   const unsigned int stopId = host->GetMsgID("VPINBALL", "STOP_CONTROLLER");
   host->BroadcastMsg(hostId, stopId, nullptr);
   host->ReleaseMsgID(stopId);
   Check(!c->GetRunning() && displays.empty(), game + ": stopped by the host");
   Check(AskScores().count == 0, game + ": no scores once stopped");
   c->Release();
}

int main(int argc, char** argv)
{
   if (argc < 4)
   {
      printf("usage: test-spike1 <pinmame folder> <game of libpinmame> <SPIKE 1 game> [picture folder]\n");
      return 2;
   }
   pinmameFolder = argv[1];
   const string mainGame = argv[2], spike1Game = argv[3];
   if (argc > 4)
      pictureFolder = argv[4];
   mainThread = std::this_thread::get_id();

   MsgPI::MsgPluginManager& manager = MsgPI::MsgPluginManager::GetInstance();
   manager.UpdateAPIThread();
   manager.SetSettingsHandler(
      [](const string&, MsgPI::MsgPluginManager::SettingAction action, MsgSettingDef* def)
      {
         if (action != MsgPI::MsgPluginManager::SettingAction::Load || def == nullptr)
            return;
         switch (def->type)
         {
         case MSGPI_SETTING_TYPE_INT: def->intDef.Set(def->intDef.defVal); break;
         case MSGPI_SETTING_TYPE_BOOL: def->boolDef.Set(def->boolDef.defVal); break;
         case MSGPI_SETTING_TYPE_STRING: def->stringDef.Set(string(def->propId) == "PinMAMEPath" ? pinmameFolder.c_str() : def->stringDef.defVal); break;
         default: break;
         }
      });
   const auto hostPlugin = manager.RegisterPlugin("vpx", "VPX", "", "", "", "", HostLoad, HostUnload);
   const auto pinmamePlugin = manager.RegisterPlugin("PinMAME", "PinMAME", "", "", "", "", PinMAMEPluginLoad, PinMAMEPluginUnload);
   manager.LoadPlugin(*hostPlugin);
   manager.LoadPlugin(*pinmamePlugin);
   {
      ResURIResolver resolver(*host, hostId, true, true, true, true);

      Reset();
      Controller* c = static_cast<Controller*>(controllerClass->CreateObject());
      c->SetGameName("nosuchgame");
      Check(lastScriptError == "Game name not found." && !IsSpike1LibInUse(), "a name nobody knows fails as before");
      c->Release();

      PlayMainGame(resolver, mainGame, "First table");
      if (!getenv("NO_SPIKE1")) // To tell a fault of libpinmame's own restart from one of the change of library
         PlaySpike1Game(resolver, spike1Game);
      PlayMainGame(resolver, mainGame, "Third table");

      // A SPIKE 1 table still running when the plugin goes
      c = StartTable(spike1Game);
      manager.ProcessAsyncCallbacks();
      manager.UnloadPlugin(*pinmamePlugin);
      Check(!IsSpike1LibInUse() && displays.empty(), "the plugin unloads while a SPIKE 1 game runs");
   }
   Check(!wrongThread, "the host is only called on its main thread");
   printf(fails == 0 ? "ALL PASS\n" : "%d FAILED\n", fails);
   fflush(stdout);
   _exit(fails == 0 ? 0 : 1);
}
