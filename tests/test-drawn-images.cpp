// Which images of a table a phone keeps when they do not all fit (src/core/DrawnImages.h): those drawn in one of its last games.
// The lists are as the player saves them when a table closes: "age" counts the games since an image was drawn last.
//
//    g++ -std=c++20 -Isrc -Ithird-party/include tests/test-drawn-images.cpp third-party/include/tinyxml2/tinyxml2.cpp -o /tmp/tdi && /tmp/tdi
//
// With a list from a phone, the number of images kept now and after each further game that draws the same ones: /tmp/tdi used_textures.xml
#include "core/DrawnImages.h"

#include <cstdio>
#include <string>

static int failures = 0;
static void check(const bool ok, const std::string& what)
{
   printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
   failures += !ok;
}

static std::unordered_set<std::string> Kept(const std::string& entries)
{
   tinyxml2::XMLDocument doc;
   if (doc.Parse(("<?xml version=\"1.0\"?><textures>" + entries + "</textures>").c_str()) != tinyxml2::XML_SUCCESS)
      return { "the list is not XML" };
   return DrawnImages::DrawnLately(doc.FirstChildElement("textures"));
}

static std::string Entry(const std::string& name, const int age) { return "<texture linear=\"false\" age=\"" + std::to_string(age) + "\">" + name + "</texture>"; }

int main(int argc, char** argv)
{
   using Names = std::unordered_set<std::string>;

   check(Kept(Entry("playfield", 0) + Entry("wizard mode", 2)) == Names { "playfield", "wizard mode" }, "an image not drawn for two games is kept");
   check(Kept(Entry("playfield", 0) + Entry("VR room", 3)) == Names { "playfield" }, "after three games without it, it is not");
   check(Kept(Entry("playfield", 0) + Entry("VR room", 99)) == Names { "playfield" }, "nor later on, while it still is on the list");
   check(Kept("<texture linear=\"true\">normal map</texture>") == Names { "normal map" }, "one without an age is kept");
   check(Kept(Entry("playfield", 0) + "<texture linear=\"false\" age=\"0\"/>") == Names { "playfield" }, "an entry without a name is passed over");
   // Kept would be none, which means that no list is there, and the player would load every image of the table
   check(Kept(Entry("playfield", 4) + Entry("plastics", 3)) == Names { "playfield", "plastics" }, "nothing drawn lately: the whole list is kept");
   check(DrawnImages::DrawnLately(nullptr).empty() && Kept("").empty(), "no list, or an empty one: none");

   if (argc > 1)
   {
      tinyxml2::XMLDocument doc;
      if (doc.LoadFile(argv[1]) != tinyxml2::XML_SUCCESS)
         return 2;
      for (int game = 0; game < 5; game++)
      {
         printf("      %d more games: %zu images\n", game, DrawnImages::DrawnLately(doc.FirstChildElement("textures")).size());
         for (auto node = doc.FirstChildElement("textures")->FirstChildElement("texture"); node != nullptr; node = node->NextSiblingElement("texture"))
            if (const int age = node->IntAttribute("age"); age > 0)
               node->SetAttribute("age", age + 1);
      }
   }

   printf(failures ? "%d FAILED\n" : "ALL PASS (%d failures)\n", failures);
   return failures != 0;
}
