// The images of a table that loads: four threads add them while the render thread goes through them, with the same handshake
// as RenderDevice::UploadTexture and RenderThread. As on Android, none is finished before the table is drawn, so the list only
// grows. And as on a phone that is out of memory, the render thread is held up now and then, on any image.
// With --direct it goes through the shared list itself, as it did: build with -fsanitize=address.
//
//    g++ -std=c++20 -Isrc tests/test-pending-uploads.cpp -pthread -o /tmp/tpu && /tmp/tpu
#include "renderer/PendingUploads.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <semaphore>
#include <thread>

static int failures = 0;
static void check(const bool ok, const char* const what)
{
   printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
   failures += !ok;
}

struct Image
{
   const int number;
   int visits = 0; // render thread only
   int finished = 0;
};

struct Shared // the list as it was
{
   std::vector<std::shared_ptr<Image>> images;
   void Add(std::shared_ptr<Image> image) { images.push_back(std::move(image)); }
   bool IsEmpty() const { return images.empty(); }
   template <typename Upload> void Process(Upload&& upload)
   {
      for (auto it = images.cbegin(); it != images.cend();)
         if (upload(**it))
            it = images.erase(it);
         else
            ++it;
   }
};

template <typename List> static void Load(const int count)
{
   List list;
   std::mutex frameMutex, loadMutex;
   std::atomic<bool> framePending { false }, drawn { false }, stop { false };
   std::counting_semaphore<> frameReady { 0 };
   std::vector<int> order;

   std::thread render([&] {
      unsigned int visits = 0;
      while (true)
      {
         frameReady.acquire();
         if (stop)
            return;
         if (!framePending)
            continue;
         {
            const std::lock_guard lock(frameMutex);
            framePending = false;
         }
         const bool draws = drawn; // the same for a whole frame
         list.Process([&](Image& image) {
            ++image.visits;
            if (++visits % 97 == 0)
               std::this_thread::sleep_for(std::chrono::microseconds(50));
            if (!draws)
               return false;
            ++image.finished;
            order.push_back(image.number);
            return true;
         });
      }
   });
   auto submit = [&] { // RenderDevice::SubmitRenderFrame, off the render thread
      framePending = true;
      frameMutex.unlock();
      frameReady.release();
      while (framePending)
         std::this_thread::yield();
      frameMutex.lock();
   };

   std::vector<std::shared_ptr<Image>> all;
   for (int i = 0; i < count; ++i)
      all.push_back(std::make_shared<Image>(Image { i }));
   std::atomic<int> next { 0 };
   std::vector<int> added;
   std::vector<std::thread> loaders;
   for (int t = 0; t < 4; ++t)
      loaders.emplace_back([&] {
         for (int i; (i = next++) < count;)
         {
            const std::lock_guard lock(loadMutex);
            frameMutex.lock();
            added.push_back(i);
            list.Add(all[i]);
            submit();
            submit();
            frameMutex.unlock();
         }
      });
   for (auto& loader : loaders)
      loader.join();
   drawn = true;
   frameMutex.lock();
   submit();
   submit();
   frameMutex.unlock();
   stop = true;
   frameReady.release();
   render.join();

   int once = 0, visited = 0;
   for (const auto& image : all)
   {
      once += image->finished == 1;
      visited += image->visits > 1;
   }
   check(once == count, "every image is finished, and once");
   check(visited > 0, "the render thread did go through them while they came");
   check(order == added, "in the order they came");
   check(list.IsEmpty(), "none is left");
}

int main(const int argc, char** argv)
{
   const bool direct = argc > 1 && !strcmp(argv[1], "--direct");
   for (int i = 0; i < 20; ++i)
      direct ? Load<Shared>(300) : Load<PendingUploads<Image>>(300); // Godzilla: about 200
   printf(failures ? "%d FAILED\n" : "ALL PASS (%d failures)\n", failures);
   return failures != 0;
}
