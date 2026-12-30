// license:GPLv3+
//
// Stand-in for libdmdutil, for tests/dmdutil/test-external-dmd.cpp. It has the calls the plugin
// makes, and the two frame buffers of the real DMD::Update (libdmdutil 5879c321, DMD.h):
//   uint8_t data[256 * 64 * 3], uint16_t segData[256 * 64]
// The real library copies a frame into them without a size check, and Android then aborts the
// game. Here a frame that does not fit is recorded as an overflow instead of being copied.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define DMDUTILCALLBACK

enum DMDUtil_LogLevel
{
   DMDUtil_LogLevel_INFO = 0,
   DMDUtil_LogLevel_DEBUG = 1,
   DMDUtil_LogLevel_ERROR = 2
};
typedef void(DMDUTILCALLBACK* DMDUtil_LogCallback)(DMDUtil_LogLevel logLevel, const char* format, va_list args);

namespace DMDUtil
{

struct SentFrame
{
   int bits = 0; // 24 or 16
   int width = 0;
   int height = 0;
   bool overflow = false;
   std::vector<uint8_t> rgb24;
   std::vector<uint16_t> rgb16;
};

inline std::mutex sentMutex;
inline std::vector<SentFrame> sent;

// A dmdserver that does not answer: the real FindDisplays sits in the connect until the system gives up
inline std::mutex answerMutex;
inline std::condition_variable answerChanged;
inline bool answers = true;
inline std::atomic<int> waiting { 0 };
inline std::atomic<int> alive { 0 }; // displays made and not deleted

class DMD
{
public:
   DMD() { alive++; }
   ~DMD() { alive--; }
   bool FindDisplays()
   {
      std::unique_lock<std::mutex> lock(answerMutex);
      waiting++;
      answerChanged.wait(lock, [] { return answers; });
      waiting--;
      return true;
   }
   void DumpDMDTxt() { }
   void DumpDMDRaw() { }

   void UpdateRGB24Data(const uint8_t* pData, uint16_t width, uint16_t height, bool = false)
   {
      SentFrame f;
      f.bits = 24;
      f.width = width;
      f.height = height;
      const size_t n = (size_t)width * height * 3;
      f.overflow = n > 256 * 64 * 3;
      if (pData && !f.overflow)
         f.rgb24.assign(pData, pData + n);
      std::lock_guard<std::mutex> lock(sentMutex);
      sent.push_back(std::move(f));
   }

   void UpdateRGB16Data(const uint16_t* pData, uint16_t width, uint16_t height, bool = false)
   {
      SentFrame f;
      f.bits = 16;
      f.width = width;
      f.height = height;
      const size_t n = (size_t)width * height;
      f.overflow = n > 256 * 64;
      if (pData && !f.overflow)
         f.rgb16.assign(pData, pData + n);
      std::lock_guard<std::mutex> lock(sentMutex);
      sent.push_back(std::move(f));
   }
};

class Config
{
public:
   static Config* GetInstance()
   {
      static Config config;
      return &config;
   }
   void SetLogCallback(DMDUtil_LogCallback) { }
   void SetZeDMD(bool) { }
   void SetZeDMDDevice(const char*) { }
   void SetZeDMDDebug(bool) { }
   void SetZeDMDBrightness(int) { }
   void SetZeDMDWiFiEnabled(bool) { }
   void SetZeDMDWiFiAddr(const char*) { }
   void SetPixelcade(bool) { }
   void SetPixelcadeDevice(const char*) { }
   void SetDMDServer(bool) { }
   void SetDMDServerAddr(const char*) { }
   void SetDMDServerPort(int) { }
};

}
