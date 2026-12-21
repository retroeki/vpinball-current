// license:GPLv3+

#include "MsgAdapter.h"
#include "plugins/ControllerPlugin.h"

#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace VPMU {

///////////////////////////////////////////////////////////////////////////////////////////////////
// VPX 10.9's layouts, as VPMU's libpinmame uses them (VPMU src/libpinmame/plugins/MsgPlugin.h and ControllerPlugin.h)

namespace V109 {

typedef void(MSGPIAPI* msg_callback)(const unsigned int msgId, void* context, void* msgData);
typedef void(MSGPIAPI* timer_callback)(void* userData);

struct MsgPluginAPI
{
   int version; // 1
   unsigned int(MSGPIAPI* GetPluginEndpoint)(const char* id);
   void(MSGPIAPI* GetEndpointInfo)(const uint32_t endpointId, MsgEndpointInfo* info);
   unsigned int(MSGPIAPI* GetMsgID)(const char* name_space, const char* name);
   void(MSGPIAPI* SubscribeMsg)(const uint32_t endpointId, const unsigned int msgId, const msg_callback callback, void* userData);
   void(MSGPIAPI* UnsubscribeMsg)(const unsigned int msgId, const msg_callback callback, void* userData);
   void(MSGPIAPI* BroadcastMsg)(const uint32_t endpointId, const unsigned int msgId, void* data);
   void(MSGPIAPI* SendMsg)(const uint32_t endpointId, const unsigned int msgId, const uint32_t targetEndpointId, void* data);
   void(MSGPIAPI* ReleaseMsgID)(const unsigned int msgId);
   void(MSGPIAPI* RegisterSetting)(const uint32_t endpointId, MsgSettingDef* settingDef);
   void(MSGPIAPI* SaveSetting)(const uint32_t endpointId, MsgSettingDef* settingDef);
   void(MSGPIAPI* RunOnMainThread)(const uint32_t endpointId, const double delayInS, const timer_callback callback, void* userData);
   void(MSGPIAPI* FlushPendingCallbacks)(const uint32_t endpointId);
};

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

struct GetDisplaySrcMsg
{
   unsigned int maxEntryCount;
   unsigned int count;
   DisplaySrcId* entries;
};

struct AudioUpdateMsg
{
   CtlResId sourceId;
   CtlResId streamId;
   unsigned int channelFormat; // 0 mono, 1 stereo
   unsigned int sampleFormat; // 0 int16, 1 float
   double sampleRate;
   float volume;
   unsigned int bufferSize;
   uint8_t* buffer;
};

constexpr uint32_t HARDWARE_CRT_DISPLAY = 0x00040000; // our fork uses this family for CTLPI_DISPLAY_HARDWARE_SEG_RENDER
constexpr uint32_t HARDWARE_LCD_DISPLAY = 0x00050000;

}

static_assert(sizeof(V109::GetDisplaySrcMsg) == sizeof(GetDisplaySrcMsg), "GetDisplaySrcMsg layouts differ");

///////////////////////////////////////////////////////////////////////////////////////////////////
// State

static const char* const PRIVATE_NS = "VPMU.private:"; // prefix of the namespace libvpmu's own messages are moved to

static const MsgPluginAPI* s_host = nullptr;
static uint32_t s_endpointId = 0;
static V109::MsgPluginAPI s_api {};

// Private ids of the messages the adapter translates (held for the adapter's lifetime)
static unsigned int s_privGetDisplays = 0;
static unsigned int s_privOnDisplaysChanged = 0;
static unsigned int s_privAudioUpdate = 0;
// This VPX's ids for them
static unsigned int s_hostGetDisplays = 0;
static unsigned int s_hostOnDisplaysChanged = 0;
static unsigned int s_hostAudioUpdate = 0;

// libvpmu's display providers (its CtrlItemProvider subscribes while it has displays)
struct Subscriber
{
   V109::msg_callback callback;
   void* userData;
};
static std::vector<Subscriber> s_displayProviders;
static bool s_hostGetDisplaysSubscribed = false;

// Frame getters: this VPX asks a display's frame by its id (any thread), libvpmu by its callContext
struct DisplayEntry
{
   uint64_t id;
   void* callContext;
   DisplayFrame(MSGPIAPI* GetRenderFrame)(void*);
   DisplayFrame(MSGPIAPI* GetIdentifyFrame)(void*);
};
static std::mutex s_displayMutex;
static std::vector<DisplayEntry> s_displays;
static std::vector<uint8_t> s_blankFrame; // returned for a display that is gone (never null, as consumers expect)

static bool s_soundEnabled = true;
static bool s_audioStreamOpen = false;

///////////////////////////////////////////////////////////////////////////////////////////////////
// Displays

static DisplayFrame MSGPIAPI GetRenderFrameThunk(const CtlResId id)
{
   std::lock_guard lock(s_displayMutex);
   for (const DisplayEntry& e : s_displays)
      if (e.id == id.id && e.GetRenderFrame)
         return e.GetRenderFrame(e.callContext);
   return { 0, s_blankFrame.data() };
}

static DisplayFrame MSGPIAPI GetIdentifyFrameThunk(const CtlResId id)
{
   std::lock_guard lock(s_displayMutex);
   for (const DisplayEntry& e : s_displays)
      if (e.id == id.id && e.GetIdentifyFrame)
         return e.GetIdentifyFrame(e.callContext);
   return { 0, s_blankFrame.data() };
}

static void MSGPIAPI OnHostGetDisplays(const unsigned int, void*, void* msgData)
{
   GetDisplaySrcMsg* msg = static_cast<GetDisplaySrcMsg*>(msgData);
   if (msg == nullptr)
      return;
   for (const Subscriber& sub : s_displayProviders)
   {
      V109::DisplaySrcId found[8] {};
      V109::GetDisplaySrcMsg query { 8, 0, found };
      sub.callback(s_privGetDisplays, sub.userData, &query);
      const unsigned int n = query.count < 8 ? query.count : 8;
      for (unsigned int i = 0; i < n; i++)
      {
         const V109::DisplaySrcId& src = found[i];
         {
            std::lock_guard lock(s_displayMutex);
            bool known = false;
            for (DisplayEntry& e : s_displays)
               if (e.id == src.id.id)
               {
                  e = { src.id.id, src.callContext, src.GetRenderFrame, src.GetIdentifyFrame };
                  known = true;
               }
            if (!known)
               s_displays.push_back({ src.id.id, src.callContext, src.GetRenderFrame, src.GetIdentifyFrame });
            const size_t frameBytes = static_cast<size_t>(src.width) * src.height * 4;
            if (s_blankFrame.size() < frameBytes)
               s_blankFrame.resize(frameBytes, 0);
         }
         if (msg->entries != nullptr && msg->count < msg->maxEntryCount)
         {
            DisplaySrcId& dst = msg->entries[msg->count];
            memset(&dst, 0, sizeof(dst));
            dst.id = src.id;
            dst.groupId = { s_endpointId, 0 };
            dst.overrideId = src.overrideId;
            dst.width = src.width;
            dst.height = src.height;
            const uint32_t family = src.hardware & CTLPI_DISPLAY_HARDWARE_FAMILY_MASK;
            dst.hardware = (family == V109::HARDWARE_CRT_DISPLAY || family == V109::HARDWARE_LCD_DISPLAY) ? CTLPI_DISPLAY_HARDWARE_UNKNOWN : src.hardware;
            dst.frameFormat = src.frameFormat;
            dst.GetRenderFrame = GetRenderFrameThunk;
            if (src.GetIdentifyFrame != nullptr)
            {
               dst.identifyFormat = src.identifyFormat;
               dst.GetIdentifyFrame = GetIdentifyFrameThunk;
            }
         }
         msg->count++;
      }
      if (query.count > 8)
         msg->count += query.count - 8;
   }
}

static void UpdateHostGetDisplaysSubscription()
{
   const bool want = !s_displayProviders.empty();
   if (want == s_hostGetDisplaysSubscribed)
      return;
   if (want)
      s_host->SubscribeMsg(s_endpointId, s_hostGetDisplays, OnHostGetDisplays, nullptr);
   else
      s_host->UnsubscribeMsg(s_hostGetDisplays, OnHostGetDisplays);
   s_hostGetDisplaysSubscribed = want;
}

static void OnDisplaysChanged()
{
   // Consumers drop the sources they had while this runs (it is synchronous): then their getters can go
   s_host->BroadcastMsg(s_endpointId, s_hostOnDisplaysChanged, nullptr);
   std::lock_guard lock(s_displayMutex);
   s_displays.clear();
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// Audio

static void OnAudioUpdate(const V109::AudioUpdateMsg* in)
{
   if (in == nullptr)
      return;
   const bool endOfStream = in->buffer == nullptr;
   if (!s_soundEnabled && !endOfStream)
   {
      if (s_audioStreamOpen)
      {
         AudioUpdateMsg end {};
         end.id = in->streamId;
         s_host->BroadcastMsg(s_endpointId, s_hostAudioUpdate, &end);
         s_audioStreamOpen = false;
      }
      return;
   }
   if (endOfStream && !s_audioStreamOpen)
      return;
   AudioUpdateMsg out {};
   out.id = in->streamId;
   out.type = (in->channelFormat == 0) ? CTLPI_AUDIO_SRC_BACKGLASS_MONO : CTLPI_AUDIO_SRC_BACKGLASS_STEREO;
   out.format = (in->sampleFormat == 0) ? CTLPI_AUDIO_FORMAT_SAMPLE_INT16 : CTLPI_AUDIO_FORMAT_SAMPLE_FLOAT;
   out.sampleRate = in->sampleRate;
   out.volume = in->volume;
   out.bufferSize = in->bufferSize;
   out.buffer = in->buffer;
   s_host->BroadcastMsg(s_endpointId, s_hostAudioUpdate, &out);
   s_audioStreamOpen = !endOfStream;
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The 10.9 API

static unsigned int MSGPIAPI A_GetPluginEndpoint(const char* id) { return s_host->GetPluginEndpoint(id); }

static void MSGPIAPI A_GetEndpointInfo(const uint32_t endpointId, MsgEndpointInfo* info) { s_host->GetEndpointInfo(endpointId, info); }

static unsigned int MSGPIAPI A_GetMsgID(const char* name_space, const char* name)
{
   // Everything goes to the private namespace: the translated messages are recognised by their private id
   const std::string ns = std::string(PRIVATE_NS) + (name_space ? name_space : "");
   return s_host->GetMsgID(ns.c_str(), name);
}

static void MSGPIAPI A_SubscribeMsg(const uint32_t endpointId, const unsigned int msgId, const V109::msg_callback callback, void* userData)
{
   if (msgId == s_privGetDisplays)
   {
      s_displayProviders.push_back({ callback, userData });
      UpdateHostGetDisplaysSubscription();
      return;
   }
   s_host->SubscribeMsg(endpointId, msgId, callback, userData);
}

static void MSGPIAPI A_UnsubscribeMsg(const unsigned int msgId, const V109::msg_callback callback, void* userData)
{
   if (msgId == s_privGetDisplays)
   {
      for (auto it = s_displayProviders.begin(); it != s_displayProviders.end(); ++it)
         if (it->callback == callback && it->userData == userData)
         {
            s_displayProviders.erase(it);
            break;
         }
      UpdateHostGetDisplaysSubscription();
      return;
   }
   s_host->UnsubscribeMsg(msgId, callback);
}

static void MSGPIAPI A_BroadcastMsg(const uint32_t endpointId, const unsigned int msgId, void* data)
{
   if (msgId == s_privOnDisplaysChanged)
   {
      OnDisplaysChanged();
      return;
   }
   if (msgId == s_privAudioUpdate)
   {
      OnAudioUpdate(static_cast<const V109::AudioUpdateMsg*>(data));
      return;
   }
   s_host->BroadcastMsg(endpointId, msgId, data);
}

static void MSGPIAPI A_SendMsg(const uint32_t endpointId, const unsigned int msgId, const uint32_t targetEndpointId, void* data)
{
   s_host->SendMsg(endpointId, msgId, targetEndpointId, data);
}

static void MSGPIAPI A_ReleaseMsgID(const unsigned int msgId) { s_host->ReleaseMsgID(msgId); }

static void MSGPIAPI A_RegisterSetting(const uint32_t endpointId, MsgSettingDef* settingDef) { s_host->RegisterSetting(endpointId, settingDef); }

static void MSGPIAPI A_SaveSetting(const uint32_t endpointId, MsgSettingDef* settingDef) { s_host->SaveSetting(endpointId, settingDef); }

static void MSGPIAPI A_RunOnMainThread(const uint32_t, const double delayInS, const V109::timer_callback callback, void* userData)
{
   s_host->RunOnMainThread(delayInS, callback, userData);
}

static void MSGPIAPI A_FlushPendingCallbacks(const uint32_t) { }

///////////////////////////////////////////////////////////////////////////////////////////////////

void* MsgAdapterCreate(const MsgPluginAPI* hostApi, uint32_t endpointId)
{
   if (s_host != nullptr)
      return &s_api;
   s_host = hostApi;
   s_endpointId = endpointId;

   s_api.version = 1;
   s_api.GetPluginEndpoint = A_GetPluginEndpoint;
   s_api.GetEndpointInfo = A_GetEndpointInfo;
   s_api.GetMsgID = A_GetMsgID;
   s_api.SubscribeMsg = A_SubscribeMsg;
   s_api.UnsubscribeMsg = A_UnsubscribeMsg;
   s_api.BroadcastMsg = A_BroadcastMsg;
   s_api.SendMsg = A_SendMsg;
   s_api.ReleaseMsgID = A_ReleaseMsgID;
   s_api.RegisterSetting = A_RegisterSetting;
   s_api.SaveSetting = A_SaveSetting;
   s_api.RunOnMainThread = A_RunOnMainThread;
   s_api.FlushPendingCallbacks = A_FlushPendingCallbacks;

   s_privGetDisplays = A_GetMsgID(CTLPI_NAMESPACE, "GetDisplays:1");
   s_privOnDisplaysChanged = A_GetMsgID(CTLPI_NAMESPACE, "OnDisplaysChanged:1");
   s_privAudioUpdate = A_GetMsgID(CTLPI_NAMESPACE, "AudioUpdate:1");
   s_hostGetDisplays = s_host->GetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_GET_SRC_MSG);
   s_hostOnDisplaysChanged = s_host->GetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_ON_SRC_CHG_MSG);
   s_hostAudioUpdate = s_host->GetMsgID(CTLPI_NAMESPACE, CTLPI_AUDIO_ON_UPDATE_MSG);
   return &s_api;
}

void MsgAdapterDestroy()
{
   if (s_host == nullptr)
      return;
   s_displayProviders.clear();
   UpdateHostGetDisplaysSubscription();
   {
      std::lock_guard lock(s_displayMutex);
      s_displays.clear();
   }
   s_host->ReleaseMsgID(s_privGetDisplays);
   s_host->ReleaseMsgID(s_privOnDisplaysChanged);
   s_host->ReleaseMsgID(s_privAudioUpdate);
   s_host->ReleaseMsgID(s_hostGetDisplays);
   s_host->ReleaseMsgID(s_hostOnDisplaysChanged);
   s_host->ReleaseMsgID(s_hostAudioUpdate);
   s_host = nullptr;
}

void MsgAdapterSetSoundEnabled(bool enabled) { s_soundEnabled = enabled; }

}
