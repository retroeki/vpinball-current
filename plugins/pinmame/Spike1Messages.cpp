// license:GPLv3+

#include "Spike1Messages.h"
#include "common.h"
#include "plugins/ControllerPlugin.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>

namespace PinMAME {

///////////////////////////////////////////////////////////////////////////////////////////////////
// The messages of VPX 10.9, as the library declares them (src/libpinmame/plugins in PinMAME)

namespace V109 {

struct MsgPluginAPI
{
   int version;
   unsigned int(MSGPIAPI* GetPluginEndpoint)(const char* id);
   void(MSGPIAPI* GetEndpointInfo)(const uint32_t endpointId, MsgEndpointInfo* info);
   unsigned int(MSGPIAPI* GetMsgID)(const char* name_space, const char* name);
   void(MSGPIAPI* SubscribeMsg)(const uint32_t endpointId, const unsigned int msgId, const msgpi_msg_callback callback, void* userData);
   void(MSGPIAPI* UnsubscribeMsg)(const unsigned int msgId, const msgpi_msg_callback callback, void* userData);
   void(MSGPIAPI* BroadcastMsg)(const uint32_t endpointId, const unsigned int msgId, void* data);
   void(MSGPIAPI* SendMsg)(const uint32_t endpointId, const unsigned int msgId, const uint32_t targetEndpointId, void* data);
   void(MSGPIAPI* ReleaseMsgID)(const unsigned int msgId);
   void(MSGPIAPI* RegisterSetting)(const uint32_t endpointId, void* settingDef);
   void(MSGPIAPI* SaveSetting)(const uint32_t endpointId, void* settingDef);
   void(MSGPIAPI* RunOnMainThread)(const uint32_t endpointId, const double delayInS, const msgpi_timer_callback callback, void* userData);
   void(MSGPIAPI* FlushPendingCallbacks)(const uint32_t endpointId);
};

struct ControllerDef
{
   uint32_t endpointId;
   const char* gameId; // "pinmame::" and the game's name
};

constexpr int StateFormatUInt8 = 1;
constexpr int StateFormatInt32 = 7;
constexpr int StateFormatFloat = 9;

struct StateDef
{
   const char* name;
   const char* desc;
   uint32_t mappingId;
   int dataFormat;
   int semanticType;
   void* callContext;
   void(MSGPIAPI* GetState)(void* callContext, void* pResult);
   void(MSGPIAPI* SetState)(void* callContext, const void* pValue);
};

// resId of the state groups
constexpr uint32_t GroupSolenoid = 1; // 1 based numbers
constexpr uint32_t GroupGI = 2; // 0 based numbers
constexpr uint32_t GroupLamp = 3;
constexpr uint32_t GroupMech = 4;
constexpr uint32_t GroupSwitch = 5;
constexpr uint32_t GroupDipSwitch = 6; // 1 based numbers

struct StateSrcId
{
   CtlResId id;
   const char* name;
   const char* desc;
   unsigned int nStates;
   StateDef* stateDefs;
};

constexpr unsigned int DisplayFormatSBGRA8888 = 4; // The host has no such format
constexpr uint32_t DisplayHardwareCrt = 0x00040000; // What the library calls every video display, a SPIKE 1 game's LCD included
constexpr uint32_t DisplayHardwareLcd = 0x00050000;

struct DisplaySrcId
{
   CtlResId id;
   CtlResId overrideId;
   unsigned int width;
   unsigned int height;
   uint32_t hardware;
   void* callContext;
   unsigned int frameFormat;
   DisplayFrame(MSGPIAPI* GetRenderFrame)(void* callContext);
   unsigned int identifyFormat;
   DisplayFrame(MSGPIAPI* GetIdentifyFrame)(void* callContext);
};

struct SegSrcId
{
   CtlResId id;
   CtlResId groupId;
   uint32_t hardware;
   unsigned int nElements;
   SegElementType elementType[CTLPI_SEG_MAX_DISP_ELEMENTS];
   void* callContext;
   SegDisplayFrame(MSGPIAPI* GetState)(void* callContext);
};

struct AudioUpdateMsg
{
   CtlResId sourceId;
   CtlResId streamId;
   unsigned int channelFormat;
   unsigned int sampleFormat;
   double sampleRate;
   float volume;
   unsigned int bufferSize;
   uint8_t* buffer;
};

// All the "get" messages have this shape
template <class T> struct GetSrcMsg
{
   unsigned int maxEntryCount;
   unsigned int count;
   T* entries;
};

}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The library's side: the few messages that matter here, known by name. The library is the only one on this bus

enum PrivateMsg : unsigned int
{
   PM_Other = 1,
   PM_GetControllers,
   PM_OnControllersChanged,
   PM_GetStates,
   PM_OnStatesChanged,
   PM_GetDisplays,
   PM_OnDisplaysChanged,
   PM_GetSegDisplays,
   PM_OnSegDisplaysChanged,
   PM_AudioUpdate,
};

struct PrivateSubscription
{
   unsigned int msgId;
   msgpi_msg_callback callback;
   void* userData;
};

static const MsgPluginAPI* s_host = nullptr;
static uint32_t s_endpointId = 0;
static bool (*s_soundEnabled)() = nullptr;
static vector<PrivateSubscription> s_subscriptions;

template <class T> static vector<T> Query(const unsigned int msgId)
{
   V109::GetSrcMsg<T> msg { 0, 0, nullptr };
   const vector<PrivateSubscription> subscriptions = s_subscriptions;
   for (const PrivateSubscription& sub : subscriptions)
      if (sub.msgId == msgId)
         sub.callback(msgId, sub.userData, &msg);
   vector<T> list(msg.count);
   msg = { msg.count, 0, list.data() };
   if (!list.empty())
      for (const PrivateSubscription& sub : subscriptions)
         if (sub.msgId == msgId)
            sub.callback(msgId, sub.userData, &msg);
   return list;
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The host's side

static unsigned int s_onGameStartId = 0, s_onGameEndId = 0;
static unsigned int s_getDisplaysId = 0, s_onDisplaysChangedId = 0;
static unsigned int s_getSegsId = 0, s_onSegsChangedId = 0;
static unsigned int s_getDevicesId = 0, s_onDevicesChangedId = 0;
static unsigned int s_getInputsId = 0, s_onInputsChangedId = 0;
static unsigned int s_audioUpdateId = 0;

struct Display
{
   V109::DisplaySrcId src;
   DisplaySrcId host;
   // A colour display comes as b,g,r,a and goes out as r,g,b. Three buffers, so that a frame handed out is not written again at once
   std::mutex mutex;
   vector<uint8_t> rgb[3];
   unsigned int rgbPos = 0;
   unsigned int rgbFrameId = 0;
   bool hasRgb = false;
};

struct SegDisplay
{
   V109::SegSrcId src;
   SegSrcId host;
};

struct State
{
   V109::StateDef src; // GetState is null for a number the game does not have
   bool isLevel; // 0 to 1, against a position or a count
};

// Filled on the main thread, when the library says that something changed. The states are read from any thread: the getters
// of the library may only be called while it publishes them, so they are called with the lock held
static std::shared_mutex s_mutex;
static vector<std::unique_ptr<Display>> s_displays;
static vector<std::unique_ptr<SegDisplay>> s_segs;
static vector<State> s_devices, s_inputs;

// Only used on the main thread
static vector<DeviceDef> s_deviceDefs, s_inputDefs;
static vector<string> s_deviceNames, s_inputNames;
static string s_gameName; // The name announced to the host, empty when no game runs
static bool s_streaming = false;

// What a display or segment source gives to someone who still asks after it is gone
static const void* BlankFrame()
{
   static const vector<uint8_t> blank(1024 * 1024, 0);
   return blank.data();
}

static DisplayFrame MSGPIAPI HostGetRenderFrame(const CtlResId id)
{
   std::shared_lock lock(s_mutex);
   if (id.resId >= s_displays.size())
      return { 0, BlankFrame() };
   Display& display = *s_displays[id.resId];
   const DisplayFrame frame = display.src.GetRenderFrame(display.src.callContext);
   if (display.src.frameFormat != V109::DisplayFormatSBGRA8888 || frame.frame == nullptr)
      return frame;

   std::lock_guard rgbLock(display.mutex);
   if (!display.hasRgb || display.rgbFrameId != frame.frameId)
   {
      display.rgbPos = (display.rgbPos + 1) % 3;
      const size_t nPixels = static_cast<size_t>(display.src.width) * display.src.height;
      vector<uint8_t>& rgb = display.rgb[display.rgbPos];
      rgb.resize(nPixels * 3);
      const uint8_t* src = static_cast<const uint8_t*>(frame.frame);
      uint8_t* dst = rgb.data();
      for (size_t i = 0; i < nPixels; i++, src += 4, dst += 3)
      {
         dst[0] = src[2];
         dst[1] = src[1];
         dst[2] = src[0];
      }
      display.rgbFrameId = frame.frameId;
      display.hasRgb = true;
   }
   return { frame.frameId, display.rgb[display.rgbPos].data() };
}

static DisplayFrame MSGPIAPI HostGetIdentifyFrame(const CtlResId id)
{
   std::shared_lock lock(s_mutex);
   if (id.resId >= s_displays.size() || s_displays[id.resId]->src.GetIdentifyFrame == nullptr)
      return { 0, BlankFrame() };
   return s_displays[id.resId]->src.GetIdentifyFrame(s_displays[id.resId]->src.callContext);
}

static SegDisplayFrame MSGPIAPI HostGetSegState(const CtlResId id)
{
   std::shared_lock lock(s_mutex);
   if (id.resId >= s_segs.size())
      return { 0, static_cast<const float*>(BlankFrame()) };
   return s_segs[id.resId]->src.GetState(s_segs[id.resId]->src.callContext);
}

static float ReadState(const State& state)
{
   if (state.src.GetState == nullptr)
      return 0.f;
   union
   {
      uint8_t asUInt8;
      int32_t asInt32;
      float asFloat;
      uint64_t space[4];
   } value = {};
   state.src.GetState(state.src.callContext, &value);
   switch (state.src.dataFormat)
   {
   case V109::StateFormatUInt8: return static_cast<float>(value.asUInt8);
   case V109::StateFormatInt32: return static_cast<float>(value.asInt32);
   case V109::StateFormatFloat: return value.asFloat;
   default: return 0.f;
   }
}

static float MSGPIAPI HostGetDeviceFloatState(const unsigned int index)
{
   std::shared_lock lock(s_mutex);
   return index < s_devices.size() ? ReadState(s_devices[index]) : 0.f;
}

static uint8_t MSGPIAPI HostGetDeviceByteState(const unsigned int index)
{
   std::shared_lock lock(s_mutex);
   if (index >= s_devices.size())
      return 0;
   const float v = ReadState(s_devices[index]);
   if (!s_devices[index].isLevel)
      return static_cast<uint8_t>(static_cast<int>(v));
   return static_cast<uint8_t>(255.f * (v < 0.f ? 0.f : v > 1.f ? 1.f : v));
}

static int MSGPIAPI HostGetInputState(const unsigned int index)
{
   std::shared_lock lock(s_mutex);
   return index < s_inputs.size() && ReadState(s_inputs[index]) != 0.f ? 1 : 0;
}

static void MSGPIAPI HostSetInputState(const unsigned int index, const int isSet)
{
   std::shared_lock lock(s_mutex);
   if (index >= s_inputs.size() || s_inputs[index].src.SetState == nullptr || s_inputs[index].src.dataFormat != V109::StateFormatUInt8)
      return;
   const uint8_t value = isSet ? 1 : 0;
   s_inputs[index].src.SetState(s_inputs[index].src.callContext, &value);
}

static void OnHostGetDisplays(const unsigned int, void*, void* msgData)
{
   GetDisplaySrcMsg& msg = *static_cast<GetDisplaySrcMsg*>(msgData);
   for (const auto& display : s_displays)
   {
      if (msg.count < msg.maxEntryCount)
         msg.entries[msg.count] = display->host;
      msg.count++;
   }
}

static void OnHostGetSegs(const unsigned int, void*, void* msgData)
{
   GetSegSrcMsg& msg = *static_cast<GetSegSrcMsg*>(msgData);
   for (const auto& seg : s_segs)
   {
      if (msg.count < msg.maxEntryCount)
         msg.entries[msg.count] = seg->host;
      msg.count++;
   }
}

static void OnHostGetDevices(const unsigned int, void*, void* msgData)
{
   if (s_deviceDefs.empty())
      return;
   GetDevSrcMsg& msg = *static_cast<GetDevSrcMsg*>(msgData);
   if (msg.count < msg.maxEntryCount)
      msg.entries[msg.count] = { { { s_endpointId, 0 } }, static_cast<unsigned int>(s_deviceDefs.size()), s_deviceDefs.data(), HostGetDeviceByteState, HostGetDeviceFloatState };
   msg.count++;
}

static void OnHostGetInputs(const unsigned int, void*, void* msgData)
{
   if (s_inputDefs.empty())
      return;
   GetInputSrcMsg& msg = *static_cast<GetInputSrcMsg*>(msgData);
   if (msg.count < msg.maxEntryCount)
      msg.entries[msg.count] = { { { s_endpointId, 0 } }, static_cast<unsigned int>(s_inputDefs.size()), s_inputDefs.data(), HostGetInputState, HostSetInputState };
   msg.count++;
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// From the library to the host

static void UpdateDisplays()
{
   vector<std::unique_ptr<Display>> displays;
   for (const V109::DisplaySrcId& src : Query<V109::DisplaySrcId>(PM_GetDisplays))
   {
      auto display = std::make_unique<Display>();
      display->src = src;
      DisplaySrcId& host = display->host;
      host = {};
      host.id = { { s_endpointId, static_cast<uint32_t>(displays.size()) } }; // The library numbers them the same way
      host.groupId = { { s_endpointId, 0 } };
      host.width = src.width;
      host.height = src.height;
      const uint32_t family = src.hardware & CTLPI_DISPLAY_HARDWARE_FAMILY_MASK;
      host.hardware = (family == V109::DisplayHardwareCrt || family == V109::DisplayHardwareLcd) ? CTLPI_DISPLAY_HARDWARE_LCD_DISPLAY : src.hardware;
      host.frameFormat = src.frameFormat == V109::DisplayFormatSBGRA8888 ? CTLPI_DISPLAY_FORMAT_SRGB888 : src.frameFormat;
      host.GetRenderFrame = HostGetRenderFrame;
      if (src.GetIdentifyFrame != nullptr)
      {
         host.identifyFormat = src.identifyFormat;
         host.GetIdentifyFrame = HostGetIdentifyFrame;
      }
      displays.push_back(std::move(display));
   }
   {
      std::unique_lock lock(s_mutex);
      s_displays.swap(displays);
   }
   s_host->BroadcastMsg(s_endpointId, s_onDisplaysChangedId, nullptr);
}

static void UpdateSegDisplays()
{
   vector<std::unique_ptr<SegDisplay>> segs;
   for (const V109::SegSrcId& src : Query<V109::SegSrcId>(PM_GetSegDisplays))
   {
      auto seg = std::make_unique<SegDisplay>();
      seg->src = src;
      SegSrcId& host = seg->host;
      host = {};
      host.id = { { s_endpointId, static_cast<uint32_t>(segs.size()) } };
      host.groupId = { { s_endpointId, 0 } };
      host.hardware = src.hardware;
      host.nElements = src.nElements;
      memcpy(host.elementType, src.elementType, sizeof(host.elementType));
      host.GetState = HostGetSegState;
      segs.push_back(std::move(seg));
   }
   {
      std::unique_lock lock(s_mutex);
      s_segs.swap(segs);
   }
   s_host->BroadcastMsg(s_endpointId, s_onSegsChangedId, nullptr);
}

struct StateList
{
   vector<State> states;
   vector<DeviceDef> defs;
   vector<string> names;

   void Set(const size_t index, const V109::StateDef& src, const bool isLevel, const uint16_t groupId, const uint16_t deviceId)
   {
      if (index >= states.size())
      {
         states.resize(index + 1, State {});
         defs.resize(index + 1, DeviceDef {});
         names.resize(index + 1);
      }
      states[index] = { src, isLevel };
      defs[index].groupId = groupId;
      defs[index].deviceId = deviceId;
      names[index] = src.name ? src.name : "";
   }
   void Add(const V109::StateDef& src, const bool isLevel, const uint16_t groupId, const uint16_t deviceId) { Set(states.size(), src, isLevel, groupId, deviceId); }
};

static void PublishStates(StateList& list, vector<State>& states, vector<DeviceDef>& defs, vector<string>& names, const unsigned int onChangedId)
{
   for (size_t i = 0; i < list.defs.size(); i++)
      list.defs[i].name = list.names[i].empty() ? nullptr : list.names[i].data();
   {
      std::unique_lock lock(s_mutex);
      states.swap(list.states);
   }
   defs.swap(list.defs);
   names.swap(list.names);
   s_host->BroadcastMsg(s_endpointId, onChangedId, nullptr);
   // The previous definitions (now in list) are only discarded here: they are valid until the host has heard of the change
}

static void UpdateStates()
{
   // One block of devices, laid out as libpinmame's (SetupMsgApi in libpinmame.cpp): the solenoids by number, so that the
   // index is the number - 1 whatever the game has, then the GI strings, the lamps and the mechs, told apart by group id
   StateList devices, inputs;
   const vector<V109::StateSrcId> sources = Query<V109::StateSrcId>(PM_GetStates);
   const auto forEachState = [&sources](const uint32_t groupId, const auto& process)
   {
      for (const V109::StateSrcId& source : sources)
         if (source.id.resId == groupId)
            for (unsigned int i = 0; i < source.nStates; i++)
               process(source.stateDefs[i], i);
   };
   forEachState(V109::GroupSolenoid,
      [&](const V109::StateDef& s, unsigned int)
      {
         const uint32_t no = s.mappingId;
         if (no < 1 || no > 256)
            return;
         if (no <= 32)
            devices.Set(no - 1, s, true, 0x0001, static_cast<uint16_t>(no));
         else if (no == 33)
            devices.Set(no - 1, s, true, 0x0010, 0); // Game on
         else if (no <= 50)
            devices.Set(no - 1, s, true, 0x0002, static_cast<uint16_t>(no)); // Flippers
         else
            devices.Set(no - 1, s, true, 0x0004, static_cast<uint16_t>(no - 50));
      });
   forEachState(V109::GroupGI, [&](const V109::StateDef& s, unsigned int) { devices.Add(s, true, 0x0100, static_cast<uint16_t>(s.mappingId + 1)); });
   forEachState(V109::GroupLamp, [&](const V109::StateDef& s, unsigned int) { devices.Add(s, true, 0x0200, static_cast<uint16_t>(s.mappingId)); });
   forEachState(V109::GroupMech, [&](const V109::StateDef& s, unsigned int) { devices.Add(s, false, 0x0300, static_cast<uint16_t>(s.mappingId)); });
   forEachState(V109::GroupSwitch, [&](const V109::StateDef& s, unsigned int) { inputs.Add(s, false, 0x0001, static_cast<uint16_t>(s.mappingId)); });
   forEachState(V109::GroupDipSwitch, [&](const V109::StateDef& s, unsigned int) { inputs.Add(s, false, 0x0002, static_cast<uint16_t>(s.mappingId)); });
   PublishStates(devices, s_devices, s_deviceDefs, s_deviceNames, s_onDevicesChangedId);
   PublishStates(inputs, s_inputs, s_inputDefs, s_inputNames, s_onInputsChangedId);
}

static void UpdateController()
{
   string gameName;
   if (const vector<V109::ControllerDef> controllers = Query<V109::ControllerDef>(PM_GetControllers); !controllers.empty() && controllers[0].gameId != nullptr)
   {
      gameName = controllers[0].gameId;
      if (const size_t pos = gameName.rfind("::"); pos != string::npos)
         gameName.erase(0, pos + 2);
   }
   if (gameName == s_gameName)
      return;
   if (!s_gameName.empty())
      s_host->BroadcastMsg(s_endpointId, s_onGameEndId, nullptr);
   s_gameName = gameName;
   if (!s_gameName.empty())
   {
      CtlOnGameStartMsg msg = { s_gameName.c_str() };
      s_host->BroadcastMsg(s_endpointId, s_onGameStartId, &msg);
   }
}

static void EndAudio()
{
   if (!s_streaming)
      return;
   s_streaming = false;
   AudioUpdateMsg msg = {};
   msg.id = { { s_endpointId, 0 } };
   s_host->BroadcastMsg(s_endpointId, s_audioUpdateId, &msg); // Without a buffer: end of stream
}

static void ForwardAudio(const V109::AudioUpdateMsg& src)
{
   if (src.buffer == nullptr)
   {
      EndAudio();
      return;
   }
   if (!s_soundEnabled())
      return;
   s_streaming = true;
   AudioUpdateMsg msg = {};
   msg.id = { { s_endpointId, 0 } };
   msg.type = src.channelFormat == 0 ? CTLPI_AUDIO_SRC_BACKGLASS_MONO : CTLPI_AUDIO_SRC_BACKGLASS_STEREO;
   msg.format = src.sampleFormat == 0 ? CTLPI_AUDIO_FORMAT_SAMPLE_INT16 : CTLPI_AUDIO_FORMAT_SAMPLE_FLOAT;
   msg.sampleRate = src.sampleRate;
   msg.volume = src.volume;
   msg.bufferSize = src.bufferSize;
   msg.buffer = src.buffer;
   s_host->BroadcastMsg(s_endpointId, s_audioUpdateId, &msg);
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The API given to the library

// What the emulation thread queues for the main thread carries the game it was queued by. The main thread may only get to
// it once that game is stopped (on iOS, where every table plays in the same process, in the next table's game loop).
static std::atomic<unsigned int> s_session { 0 };
static bool s_ignoreBroadcasts = false;

struct DeferredCall
{
   msgpi_timer_callback callback;
   void* userData;
   unsigned int session;
};

static void RunDeferredCall(void* userData)
{
   const std::unique_ptr<DeferredCall> call(static_cast<DeferredCall*>(userData));
   if (s_host != nullptr && call->session == s_session.load())
      call->callback(call->userData);
   else if (call->userData != nullptr)
   {
      // Of a stopped game, with data that the callback frees: run it, but let nothing through. The library must still have
      // this API then, even if another library is in use by now
      s_ignoreBroadcasts = true;
      call->callback(call->userData);
      s_ignoreBroadcasts = false;
   }
   // Without data it is the start of a game that has since been stopped: dropped
}

static unsigned int MSGPIAPI A_GetPluginEndpoint(const char* id) { return s_host ? s_host->GetPluginEndpoint(id) : 0; }
static void MSGPIAPI A_GetEndpointInfo(const uint32_t endpointId, MsgEndpointInfo* info)
{
   if (s_host)
      s_host->GetEndpointInfo(endpointId, info);
}
static unsigned int MSGPIAPI A_GetMsgID(const char* name_space, const char* name)
{
   static constexpr struct
   {
      const char* name;
      PrivateMsg id;
   } known[] = {
      { "GetControllers:1", PM_GetControllers },
      { "OnControllersChanged:1", PM_OnControllersChanged },
      { "GetStateSrc:1", PM_GetStates },
      { "OnStateSrcChanged:1", PM_OnStatesChanged },
      { "GetDisplays:1", PM_GetDisplays },
      { "OnDisplaysChanged:1", PM_OnDisplaysChanged },
      { "GetSegDisplays:1", PM_GetSegDisplays },
      { "OnSegDisplaysChanged:1", PM_OnSegDisplaysChanged },
      { "AudioUpdate:1", PM_AudioUpdate },
   };
   if (strcmp(name_space, CTLPI_NAMESPACE) == 0)
      for (const auto& msg : known)
         if (strcmp(name, msg.name) == 0)
            return msg.id;
   return PM_Other;
}
static void MSGPIAPI A_ReleaseMsgID(const unsigned int) { }
static void MSGPIAPI A_SubscribeMsg(const uint32_t, const unsigned int msgId, const msgpi_msg_callback callback, void* userData)
{
   if (msgId != PM_Other)
      s_subscriptions.push_back({ msgId, callback, userData });
}
static void MSGPIAPI A_UnsubscribeMsg(const unsigned int msgId, const msgpi_msg_callback callback, void* userData)
{
   std::erase_if(s_subscriptions, [&](const PrivateSubscription& s) { return s.msgId == msgId && s.callback == callback && s.userData == userData; });
}
static void MSGPIAPI A_BroadcastMsg(const uint32_t, const unsigned int msgId, void* data)
{
   if (s_host == nullptr || s_ignoreBroadcasts)
      return;
   switch (msgId)
   {
   case PM_OnControllersChanged: UpdateController(); break;
   case PM_OnStatesChanged: UpdateStates(); break;
   case PM_OnDisplaysChanged: UpdateDisplays(); break;
   case PM_OnSegDisplaysChanged: UpdateSegDisplays(); break;
   case PM_AudioUpdate: ForwardAudio(*static_cast<const V109::AudioUpdateMsg*>(data)); break;
   default: break;
   }
}
static void MSGPIAPI A_SendMsg(const uint32_t, const unsigned int, const uint32_t, void*) { }
static void MSGPIAPI A_RegisterSetting(const uint32_t, void*) { }
static void MSGPIAPI A_SaveSetting(const uint32_t, void*) { }
static void MSGPIAPI A_RunOnMainThread(const uint32_t, const double delayInS, const msgpi_timer_callback callback, void* userData)
{
   const MsgPluginAPI* const host = s_host;
   if (host != nullptr)
      host->RunOnMainThread(delayInS, RunDeferredCall, new DeferredCall { callback, userData, s_session.load() });
}
static void MSGPIAPI A_FlushPendingCallbacks(const uint32_t) { }

static V109::MsgPluginAPI s_api = { 1, A_GetPluginEndpoint, A_GetEndpointInfo, A_GetMsgID, A_SubscribeMsg, A_UnsubscribeMsg, A_BroadcastMsg, A_SendMsg, A_ReleaseMsgID, A_RegisterSetting,
   A_SaveSetting, A_RunOnMainThread, A_FlushPendingCallbacks };

MsgPluginAPI* Spike1MessagesApi() { return reinterpret_cast<MsgPluginAPI*>(&s_api); }

void Spike1MessagesOpen(const MsgPluginAPI* host, const uint32_t endpointId, bool (*soundEnabled)())
{
   if (s_host != nullptr)
      return;
   s_endpointId = endpointId;
   s_soundEnabled = soundEnabled;
   s_onGameStartId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_EVT_ON_GAME_START);
   s_onGameEndId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_EVT_ON_GAME_END);
   s_onDisplaysChangedId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_ON_SRC_CHG_MSG);
   s_onSegsChangedId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_SEG_ON_SRC_CHG_MSG);
   s_onDevicesChangedId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_DEVICE_ON_SRC_CHG_MSG);
   s_onInputsChangedId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_INPUT_ON_SRC_CHG_MSG);
   s_audioUpdateId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_AUDIO_ON_UPDATE_MSG);
   host->SubscribeMsg(endpointId, s_getDisplaysId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_GET_SRC_MSG), OnHostGetDisplays, nullptr);
   host->SubscribeMsg(endpointId, s_getSegsId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_SEG_GET_SRC_MSG), OnHostGetSegs, nullptr);
   host->SubscribeMsg(endpointId, s_getDevicesId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_DEVICE_GET_SRC_MSG), OnHostGetDevices, nullptr);
   host->SubscribeMsg(endpointId, s_getInputsId = host->GetMsgID(CTLPI_NAMESPACE, CTLPI_INPUT_GET_SRC_MSG), OnHostGetInputs, nullptr);
   s_host = host;
}

void Spike1MessagesClose()
{
   if (s_host == nullptr)
      return;
   s_session++;
   const MsgPluginAPI* const host = s_host;
   host->UnsubscribeMsg(s_getDisplaysId, OnHostGetDisplays);
   host->UnsubscribeMsg(s_getSegsId, OnHostGetSegs);
   host->UnsubscribeMsg(s_getDevicesId, OnHostGetDevices);
   host->UnsubscribeMsg(s_getInputsId, OnHostGetInputs);
   for (const unsigned int id : { s_onGameStartId, s_onGameEndId, s_onDisplaysChangedId, s_onSegsChangedId, s_onDevicesChangedId, s_onInputsChangedId, s_audioUpdateId, s_getDisplaysId,
           s_getSegsId, s_getDevicesId, s_getInputsId })
      host->ReleaseMsgID(id);
   s_host = nullptr;
}

void Spike1MessagesGameStopping()
{
   s_session++;
   if (s_host != nullptr)
      EndAudio(); // The library would do it from the main thread, where it comes too late from now on
}

}
