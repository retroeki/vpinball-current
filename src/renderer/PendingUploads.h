// license:GPLv3+

#pragma once

#include <iterator>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

// Images that wait for the render thread. While a table loads, other threads add to them as the render thread goes through
// them: it takes them out for that, and puts back those that are not finished. It used to go through the shared list itself,
// which moved in memory under its hands when one more was added, and the app crashed (seen on a phone that was out of memory:
// that slows the render thread down).
template <typename T> class PendingUploads final
{
public:
   // Any thread
   void Add(std::shared_ptr<T> image)
   {
      const std::lock_guard lock(m_mutex);
      m_images.push_back(std::move(image));
   }

   bool IsEmpty() const
   {
      const std::lock_guard lock(m_mutex);
      return m_images.empty();
   }

   // The render thread: 'upload' for each image, in the order they came; true when that one is finished
   template <typename Upload> void Process(Upload&& upload)
   {
      std::vector<std::shared_ptr<T>> images;
      {
         const std::lock_guard lock(m_mutex);
         images.swap(m_images);
      }
      std::vector<std::shared_ptr<T>> unfinished;
      for (auto& image : images)
         if (!upload(*image))
            unfinished.push_back(std::move(image));
      if (unfinished.empty())
         return;
      const std::lock_guard lock(m_mutex);
      m_images.insert(m_images.begin(), std::make_move_iterator(unfinished.begin()), std::make_move_iterator(unfinished.end()));
   }

private:
   mutable std::mutex m_mutex;
   std::vector<std::shared_ptr<T>> m_images;
};
