// license:GPLv3+

#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

// How large the images of a table can be on a phone. Android: once it has ended that table for memory while it loaded
// (Player/TexFitStep, set by the app). iPhone: for each table, from what iOS says the app may still use. Apart from the
// player, so that it can be tested on a computer.
namespace ImageFit
{

struct Image
{
   unsigned int width, height;
   bool hdr;
   bool art; // what the player looks at: the playfield, the plastics (see SelectPlayfieldClassImages)
};

struct Sizes
{
   unsigned int dim; // the longer side at most, 0: as it is
   unsigned int artDim; // the same for the art
   size_t bytes; // what all of them take in the GPU's memory
};

// The smallest the art gets. 1024 was too small: a playfield is more than twice as long as it is wide, so it was 415 wide,
// on a screen of 1080. This is 830, and 9 MB instead of 2.
constexpr unsigned int kSmallestArt = 2048;
constexpr unsigned int kSmallest = 512;

// What comes on top of the images on Android. Measured on a Z Flip5 with a table of 2298 images, Dec 2026: up to 1670 MB of GPU memory
// with about 640 MB of images, and 719 MB for the game's own machine.
constexpr size_t kReserve = (size_t)1750 << 20;

// Four bytes a pixel, eight with HDR, and a third for the mipmaps
inline size_t Bytes(const Image& image, const unsigned int dim)
{
   size_t w = image.width, h = image.height;
   if (const size_t longer = std::max(w, h); dim != 0 && longer > dim)
   {
      w = std::max<size_t>(1, w * dim / longer);
      h = std::max<size_t>(1, h * dim / longer);
   }
   return w * h * (image.hdr ? 8 : 4) * 4 / 3;
}

// Room for images that are drawn for the first time, and so were not loaded: a quarter of them, at their smallest
inline size_t RoomFor(const std::vector<Image>& notLoaded)
{
   size_t bytes = 0;
   for (const Image& image : notLoaded)
      bytes += Bytes(image, image.art ? kSmallestArt : kSmallest);
   return bytes / 4;
}

// images: those that will be loaded. maxDim, maxArtDim: as they are set for all tables. available: 0 when it is not known.
// reserve: what has to be left when they are loaded.
inline Sizes Choose(const std::vector<Image>& images, const size_t available, const int firstStep, const unsigned int maxDim, const unsigned int maxArtDim, const size_t reserve = kReserve)
{
   constexpr struct
   {
      unsigned int dim, artDim;
   } steps[] = { { 0, 0 }, { 1280, 0 }, { 1024, 0 }, { 768, 0 }, { kSmallest, 0 }, { kSmallest, kSmallestArt } }; // 0: as it is set
   constexpr int last = (int)std::size(steps) - 1;
   const auto smaller = [](const unsigned int a, const unsigned int b) { return a == 0 ? b : b == 0 ? a : std::min(a, b); };
   for (int i = std::clamp(firstStep, 0, last);; i++)
   {
      Sizes sizes { smaller(steps[i].dim, maxDim), smaller(steps[i].artDim, maxArtDim), 0 };
      for (const Image& image : images)
         sizes.bytes += Bytes(image, image.art ? sizes.artDim : sizes.dim);
      if (i == last || available == 0 || sizes.bytes + reserve <= available)
         return sizes;
   }
}

}
