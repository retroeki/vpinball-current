// license:GPLv3+

#pragma once

#include "tinyxml2/tinyxml2.h"

#include <string>
#include <unordered_set>

// The list of the images that a table draws, which the player saves when the table closes (used_textures.xml). Apart from the
// player, so that it can be tested on a computer.
namespace DrawnImages
{

// An image that was not drawn for this many games in a row is left out, on a phone that can not hold all of them. The list itself
// keeps it for 100: one made before Dec 2026 holds what was loaded, not what was drawn. Of a table's 584 on a phone 163 were drawn.
constexpr int kGamesKept = 3;

// The names of those drawn in one of the last games. All on the list if there are none: without a name every image would be loaded.
inline std::unordered_set<std::string> DrawnLately(const tinyxml2::XMLElement* const list)
{
   std::unordered_set<std::string> lately, all;
   if (list)
      for (auto node = list->FirstChildElement("texture"); node != nullptr; node = node->NextSiblingElement("texture"))
         if (const char* const name = node->GetText(); name != nullptr)
         {
            all.insert(name);
            if (node->IntAttribute("age") < kGamesKept) // the games since it was drawn last
               lately.insert(name);
         }
   return lately.empty() ? all : lately;
}

}
