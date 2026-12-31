// How large a table's images get on Android after Android ended it for memory, and on an iPhone (src/core/ImageFit.h), with the
// real images of a table that has 2298 of them. What is expected comes from the phone and from the images themselves, not from the code.
//
//    g++ -std=c++20 -Isrc tests/test-image-fit.cpp -o /tmp/tif && /tmp/tif tests/imagefit/large-vr-mod.txt
#include "core/ImageFit.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int failures = 0;
static void check(const bool ok, const std::string& what)
{
   printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
   failures += !ok;
}

int main(int argc, char** argv)
{
   using namespace ImageFit;
   constexpr size_t MB = (size_t)1 << 20;
   std::vector<Image> all, drawn, others;
   std::ifstream file(argv[1]);
   for (std::string line; std::getline(file, line);)
   {
      std::istringstream in(line);
      int count, width, height, isDrawn, isArt;
      if (line[0] == '#' || !(in >> count >> width >> height >> isDrawn >> isArt))
         continue;
      const Image image { (unsigned)width, (unsigned)height, false, isArt != 0 };
      all.insert(all.end(), count, image);
      (isDrawn ? drawn : others).insert((isDrawn ? drawn : others).end(), count, image);
   }
   check(all.size() == 2298 && drawn.size() == 584, "the table's images are read");

   // The phone (Z Flip5) told 1712 and 1953 MB when it loaded; the 365 MB of image files that are let go come on top
   for (const size_t available : { 1712 + 365, 1953 + 365 })
   {
      const Sizes sizes = Choose(drawn, available * MB, 2, 1536, 4096);
      const std::string at = " with " + std::to_string(available) + " MB";
      check(sizes.artDim >= 2048, "the playfield stays sharp" + at + ": " + std::to_string(1803 * sizes.artDim / 4446) + " wide, it was 207");
      check(sizes.dim == 512, "the other images as before" + at);
      check(sizes.bytes / MB < 700, "all together " + std::to_string(sizes.bytes / MB) + " MB, it was 1671");
   }
   {
      const Sizes sizes = Choose(drawn, 8000 * MB, 2, 1536, 4096);
      check(sizes.dim == 1024 && sizes.artDim == 4096, "with much memory only the first step");
   }
   {
      const Sizes sizes = Choose(drawn, 8000 * MB, 5, 1536, 4096);
      check(sizes.dim == 512 && sizes.artDim == 2048, "the second try takes the smallest, whatever is free");
   }
   check(Choose(all, 1712 * MB, 2, 1536, 4096).artDim == 2048, "a table without a list of drawn images has a sharp playfield too");
   check(Choose(drawn, 0, 2, 1536, 1536).artDim == 1536, "the art is never larger than it is set");
   check(Choose(drawn, 0, 2, 1024, 4096).dim == 1024 && Choose(drawn, 0, 5, 256, 1024).dim == 256, "nor the others");
   check(Choose(drawn, 0, 2, 0, 0).dim == 1024 && Choose(drawn, 0, 2, 0, 0).artDim == 0, "no cap set: only the step's own");
   check(Bytes({ 1803, 4446, false, true }, 512) == (size_t)207 * 512 * 4 * 4 / 3, "207 x 512 at 512, as the phone's log said");
   check(Bytes({ 1803, 4446, false, true }, 2048) == (size_t)830 * 2048 * 4 * 4 / 3, "830 x 2048 at 2048, as the phone's log said");

   // An iPhone 16e told 4032 to 4059 MB when it loaded this table; 1100 MB are kept for the rest of it (player.cpp)
   {
      const Sizes sizes = Choose(all, 4032 * MB, 0, 1536, 4096, 1100 * MB);
      check(sizes.dim == 768 && sizes.artDim == 4096, "iPhone, first game: all images, and the playfield is as sharp as it gets");
   }
   {
      const size_t room = RoomFor(others);
      check(room / MB > 200 && room / MB < 300, "room for images drawn for the first time: " + std::to_string(room / MB) + " MB");
      const Sizes sizes = Choose(drawn, 4032 * MB, 0, 1536, 4096, 1100 * MB + room);
      check(sizes.dim == 1536 && sizes.artDim == 4096, "iPhone, later games: nothing is made smaller, " + std::to_string(sizes.bytes / MB) + " MB");
      const Sizes small = Choose(drawn, 2200 * MB, 0, 1536, 4096, 1100 * MB + room);
      check(small.dim == 512 && small.artDim >= 2048, "an iPhone with half of that: the playfield stays sharp");
   }

   printf(failures ? "%d FAILED\n" : "ALL PASS (%d failures)\n", failures);
   return failures != 0;
}
