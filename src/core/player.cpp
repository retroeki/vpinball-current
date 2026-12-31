// license:GPLv3+

#include "core/stdafx.h"

#ifndef __STANDALONE__
#include "BAM/BAMView.h"
#endif

#ifndef __STANDALONE__
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL_main.h>
#endif

#include "imgui/imgui_impl_sdl3.h"

#ifdef __STANDALONE__
#include "unordered_dense.h"
#endif

#ifdef __LIBVPINBALL__
#include "lib/src/VPinballLib.h"
#endif

#include <iomanip>
#include <ctime>
#include <fstream>
#include <sstream>
#include <array>
#include <filesystem>
#include "renderer/Shader.h"

#if defined(__ANDROID__)
#include <android/log.h>
#define MEM_LOG(...) __android_log_print(ANDROID_LOG_WARN, "VPinball_Mem", __VA_ARGS__)
static size_t getAvailableMemoryMB() {
   size_t availMB = 0;
   FILE* f = fopen("/proc/meminfo", "r");
   if (f) {
      char line[256];
      while (fgets(line, sizeof(line), f)) {
         if (strncmp(line, "MemAvailable:", 13) == 0) {
            unsigned long kB = 0;
            sscanf(line + 13, " %lu", &kB);
            availMB = kB / 1024;
            break;
         }
      }
      fclose(f);
   }
   return availMB;
}
#endif
#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
#include <os/proc.h> // os_proc_available_memory: what this app may still allocate before iOS ends it
#endif
#include "core/replay/ReplayRecorder.h"
#include "core/replay/ReplayGhost.h"
#include "core/replay/ReplayPlayer.h"
#include "core/versus/VersusLink.h"
#include "renderer/Anaglyph.h"
#include "renderer/VRDevice.h"
#include "renderer/typedefs3D.h"
#include "renderer/RenderCommand.h"
#ifdef EXT_CAPTURE
#include "renderer/captureExt.h"
#endif
#ifdef _MSC_VER
// Used to log which program steals the focus from VPX
#include "psapi.h"
#pragma comment(lib, "Psapi")
#endif
#include "tinyxml2/tinyxml2.h"
#include "ThreadPool.h"

#include "plugins/MsgPlugin.h"
#include "plugins/VPXPlugin.h"
#include "core/VPXPluginAPIImpl.h"
#include "core/ReelDmd.h"
#include "core/ImageFit.h"
#include "parts/dispreel.h"
#include <set>

#include "input/ScanCodes.h"

#include "utils/ushock_output.h"

// MSVC Concurrency Viewer support
// This requires to add the MSVC Concurrency SDK to the project
//#define MSVC_CONCURRENCY_VIEWER
#ifdef MSVC_CONCURRENCY_VIEWER
#include <cvmarkersobj.h>
using namespace Concurrency::diagnostic;
extern marker_series series;
#endif

using namespace VPX;

//

#define RECOMPUTEBUTTONCHECK (WM_USER+100)

#if (defined(_M_IX86) || defined(_M_X64) || defined(_M_AMD64) || defined(__i386__) || defined(__i386) || defined(__i486__) || defined(__i486) || defined(i386) || defined(__ia64__) || defined(__x86_64__))
#ifdef _MSC_VER
 #define init_cpu_detection int regs[4]; __cpuid(regs, 1);
 #define detect_no_sse (regs[3] & 0x002000000) == 0
 #define detect_sse2 (regs[3] & 0x004000000) != 0
#else
 #define init_cpu_detection __builtin_cpu_init();
 #define detect_no_sse !__builtin_cpu_supports("sse")
 #define detect_sse2 __builtin_cpu_supports("sse2")
#endif
#endif

// leave as-is as e.g. VPM relies on this
#define WIN32_PLAYER_WND_CLASSNAME _T("VPPlayer")


#include <limits>

// ---------------------------------------------------------------------------------------------------------------------
// Playfield-class image selection
//
// Player/MaxTexDimension caps every image (1536 on mobile). Player/PlayfieldMaxTexDimension is a higher cap for the
// images that carry the artwork the player actually reads on the table, granted within Player/PlayfieldTexBudgetMB of
// extra GPU memory. Which images those are is decided here, once per table, by GEOMETRY rather than by name, because
// names do not generalise: VLM (Blender lightmapper) bakes pack the playfield into 'VLM.NestmapN' atlases, and classic
// layered tables draw their GI-on / insert-text / shadow layers from images named by habit ('Layer 1 PF GI ON',
// 'pfgi', 'Tommy_Inserts_Text', ...). Measured over 72 VPW tables, Sept 2026.
//
// An LDR image qualifies when
//   - it is the table's playfield image (drawn by the implicit playfield or by the 'playfield_mesh' primitive, which
//     always renders that image whatever its own image field says), or
//   - a visible primitive (not additive-blend: that is how VLM marks lightmaps), flasher or wall draws it and the
//     object's XY-projected surface (triangle areas for meshes, outline area for flashers and walls) covers at least
//     40% of the table rectangle, its bounding box is no more than twice the table's area (drops VR rooms and
//     cabinets), it sits between 100 units below and 250 units above the playfield and spans less than 500 units in
//     height (drops cabinet bodies and backboxes), or
//   - its name contains 'playfield' or 'plastic' (the pre-2026 rule, kept so no table regresses; lowest priority).
// HDR images (EXR/HDR lightmaps, environments) never qualify.
// Candidates are ranked playfield image first, then by coverage, then by pixel count, and granted the playfield cap
// while the extra memory (cap-fitted RGBA8 + mipmaps, minus what the global cap would have used) fits the budget.
// Budget 0 = unlimited (desktop default). Every decision is logged so a device logcat shows what happened.
// ---------------------------------------------------------------------------------------------------------------------
namespace
{
   string PfLowerCase(string s)
   {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)::tolower(c); });
      return s;
   }

   // Dimensions after fitting the larger side to cap (0 = uncapped), same proportional rule as the texture loader
   void PfFittedDims(const Texture* const tex, const unsigned int cap, unsigned int& w, unsigned int& h)
   {
      w = tex->m_width;
      h = tex->m_height;
      const unsigned int m = max(w, h);
      if (cap != 0 && m > cap)
      {
         if (w >= h)
         {
            h = max(1u, (unsigned int)((uint64_t)h * cap / w));
            w = cap;
         }
         else
         {
            w = max(1u, (unsigned int)((uint64_t)w * cap / h));
            h = cap;
         }
      }
   }

   // Estimated GPU footprint after fitting to cap: RGBA8 (RGBA16F for HDR) plus a third for mipmaps
   size_t PfFittedBytes(const Texture* const tex, const unsigned int cap, const bool hdr)
   {
      unsigned int w, h;
      PfFittedDims(tex, cap, w, h);
      return ((size_t)w * h * (hdr ? 8 : 4) * 4) / 3;
   }

   size_t PfTotalSystemMemoryMB()
   {
#if defined(_MSC_VER)
      MEMORYSTATUSEX statex;
      statex.dwLength = sizeof(statex);
      return GlobalMemoryStatusEx(&statex) ? (size_t)(statex.ullTotalPhys >> 20) : 0;
#elif defined(__ANDROID__) || defined(__linux__)
      size_t totalMB = 0;
      FILE* const f = fopen("/proc/meminfo", "r");
      if (f)
      {
         char line[256];
         while (fgets(line, sizeof(line), f))
            if (strncmp(line, "MemTotal:", 9) == 0)
            {
               unsigned long kB = 0;
               sscanf(line + 9, " %lu", &kB);
               totalMB = kB / 1024;
               break;
            }
         fclose(f);
      }
      return totalMB;
#else
      return 0;
#endif
   }

   // What this app may still allocate, in bytes; 0 when it can not be told (desktop, iPhone simulator). iOS tells it for the
   // app itself and ends the app beyond it. Android tells it for the whole device.
   size_t AvailableMemory()
   {
#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
      return os_proc_available_memory();
#elif defined(__ANDROID__)
      return getAvailableMemoryMB() << 20;
#else
      return 0;
#endif
   }

   struct PfCandidate
   {
      Texture* tex;
      float coverage;    // 2 = the table's playfield image, else intersection with the table rectangle, 0 = name match only
      size_t extraBytes; // playfield-cap footprint minus global-cap footprint
      string via;
   };
}

static ankerl::unordered_dense::set<string> SelectPlayfieldClassImages(PinTable* const table, const unsigned int maxTexDim, const unsigned int playfieldMaxTexDim, const bool whateverTheyTake = false)
{
   ankerl::unordered_dense::set<string> selected;
   if (playfieldMaxTexDim == 0 || playfieldMaxTexDim <= maxTexDim)
   {
      PLOGI << "Playfield texture cap: off (PlayfieldMaxTexDimension=" << playfieldMaxTexDim << ", MaxTexDimension=" << maxTexDim << "), every image uses the global cap";
      return selected;
   }
   const int budgetMB = table->m_settings.GetPlayer_PlayfieldTexBudgetMB();

   ankerl::unordered_dense::map<string, Texture*> images;
   for (Texture* const tex : table->m_vimage)
      images[PfLowerCase(tex->m_name)] = tex;

   // Normal maps carry no artwork; they only ever reach this list through the legacy name rule ('..._plastics_NORMALS')
   ankerl::unordered_dense::set<string> normalMaps;
   for (IEditable* const edit : table->m_vedit)
      if (edit->GetItemType() == ItemTypeEnum::eItemPrimitive)
      {
         const string& nm = static_cast<Primitive*>(edit)->m_d.m_szNormalMap;
         if (!nm.empty())
            normalMaps.insert(PfLowerCase(nm));
      }

   ankerl::unordered_dense::map<string, PfCandidate> candidates;
   auto addCandidate = [&](const string& imageName, const float coverage, const string& via)
   {
      if (imageName.empty())
         return;
      const string lname = PfLowerCase(imageName);
      const auto it = images.find(lname);
      if (it == images.end())
         return;
      Texture* const tex = it->second;
      if (max(tex->m_width, tex->m_height) <= maxTexDim) // already under the global cap: nothing to gain
         return;
      if (tex->IsHDR()) // lightmaps and environments, never the artwork
         return;
      if (normalMaps.find(lname) != normalMaps.end())
         return;
      const auto c = candidates.find(lname);
      if (c == candidates.end())
         candidates.emplace(lname, PfCandidate { tex, coverage, PfFittedBytes(tex, playfieldMaxTexDim, false) - PfFittedBytes(tex, maxTexDim, false), via });
      else if (coverage > c->second.coverage)
      {
         c->second.coverage = coverage;
         c->second.via = via;
      }
   };

   // 1. The table's playfield image
   addCandidate(table->m_image, 2.f, "table playfield image"s);

   // 2. Images drawn by full-table objects on the playfield plane
   const float L = table->m_left, T = table->m_top, R = table->m_right, B = table->m_bottom;
   const float tableArea = max((R - L) * (B - T), 1.f);
   constexpr float kMinCoverage = 0.4f; // projected area, as a fraction of the table rectangle
   constexpr float kMaxOwnArea = 2.0f;
   constexpr float kMinZ = -100.f, kMaxZ = 250.f, kMaxZSpan = 500.f;
   const float fmax = std::numeric_limits<float>::max();

   // Coverage is the object's XY-PROJECTED surface on the table, not its bounding box: side blades, cabinet sides and
   // apron borders have boxes spanning the whole table but almost no projected area, and they were displacing real
   // GI-on layers under small budgets (11 of 635 tables in the Sept 2026 corpus test).
   auto considerBounds = [&](const Vertex3Ds& bmin, const Vertex3Ds& bmax, const float projectedArea, const string& via, const std::initializer_list<string>& imgs)
   {
      const float ix = max(0.f, min(bmax.x, R) - max(bmin.x, L));
      const float iy = max(0.f, min(bmax.y, B) - max(bmin.y, T));
      const float coverage = min(projectedArea, ix * iy) / tableArea;
      const float own = (bmax.x - bmin.x) * (bmax.y - bmin.y) / tableArea;
      if (coverage < kMinCoverage || own > kMaxOwnArea)
         return;
      if (bmin.z < kMinZ || bmin.z > kMaxZ || (bmax.z - bmin.z) > kMaxZSpan)
         return;
      for (const string& img : imgs)
         addCandidate(img, coverage, via);
   };
   // Bounds and polygon area (shoelace) of a drag point outline; returns false when there are no points
   auto boundsOfPoints = [fmax](const vector<CComObject<DragPoint>*>& pts, const float z0, const float z1, Vertex3Ds& bmin, Vertex3Ds& bmax, float& polyArea) -> bool
   {
      if (pts.size() < 3)
         return false;
      bmin.Set(fmax, fmax, min(z0, z1));
      bmax.Set(-fmax, -fmax, max(z0, z1));
      float twiceArea = 0.f;
      for (size_t i = 0; i < pts.size(); i++)
      {
         const Vertex3Ds& p = pts[i]->m_v;
         const Vertex3Ds& q = pts[(i + 1) % pts.size()]->m_v;
         bmin.x = min(bmin.x, p.x);
         bmin.y = min(bmin.y, p.y);
         bmax.x = max(bmax.x, p.x);
         bmax.y = max(bmax.y, p.y);
         twiceArea += p.x * q.y - q.x * p.y;
      }
      polyArea = 0.5f * fabsf(twiceArea);
      return true;
   };

   for (IEditable* const edit : table->m_vedit)
   {
      Vertex3Ds bmin(0.f, 0.f, 0.f), bmax(0.f, 0.f, 0.f);
      float polyArea = 0.f;
      switch (edit->GetItemType())
      {
      case ItemTypeEnum::eItemPrimitive:
      {
         Primitive* const prim = static_cast<Primitive*>(edit);
         if (!prim->m_d.m_visible || prim->m_d.m_addBlend || prim->m_d.m_szImage.empty())
            break;
         const Mesh& mesh = prim->m_mesh;
         if (!prim->m_d.m_use3DMesh || mesh.m_vertices.empty() || mesh.m_indices.size() < 3)
            break; // generic box/sphere primitives are never full-table artwork
         prim->RecalculateMatrices();
         const Matrix3D& toWorld = prim->GetFullMatrix();
         vector<Vertex3Ds> world;
         world.reserve(mesh.m_vertices.size());
         bmin.Set(fmax, fmax, fmax);
         bmax.Set(-fmax, -fmax, -fmax);
         for (const Vertex3D_NoTex2& v : mesh.m_vertices)
         {
            const Vertex3Ds w = toWorld.MultiplyVectorNoPerspective(Vertex3Ds(v.x, v.y, v.z));
            bmin.x = min(bmin.x, w.x);
            bmin.y = min(bmin.y, w.y);
            bmin.z = min(bmin.z, w.z);
            bmax.x = max(bmax.x, w.x);
            bmax.y = max(bmax.y, w.y);
            bmax.z = max(bmax.z, w.z);
            world.push_back(w);
         }
         // XY-projected area of the triangles whose centroid lies on the table
         float projected = 0.f;
         const size_t nv = world.size();
         for (size_t i = 0; i + 2 < mesh.m_indices.size(); i += 3)
         {
            const unsigned int ia = mesh.m_indices[i], ib = mesh.m_indices[i + 1], ic = mesh.m_indices[i + 2];
            if (ia >= nv || ib >= nv || ic >= nv)
               continue;
            const Vertex3Ds& a = world[ia];
            const Vertex3Ds& b = world[ib];
            const Vertex3Ds& c = world[ic];
            const float cx = (a.x + b.x + c.x) * (1.f / 3.f), cy = (a.y + b.y + c.y) * (1.f / 3.f);
            if (cx < L || cx > R || cy < T || cy > B)
               continue;
            projected += 0.5f * fabsf((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
         }
         considerBounds(bmin, bmax, projected, "primitive '" + prim->GetName() + '\'', { prim->m_d.m_szImage });
         break;
      }
      case ItemTypeEnum::eItemFlasher:
      {
         Flasher* const flasher = static_cast<Flasher*>(edit);
         if (!flasher->m_d.m_isVisible)
            break;
         if (boundsOfPoints(flasher->GetDragPoints(), flasher->m_d.m_height, flasher->m_d.m_height, bmin, bmax, polyArea))
            considerBounds(bmin, bmax, polyArea, "flasher '" + flasher->GetName() + '\'', { flasher->m_d.m_szImageA, flasher->m_d.m_szImageB });
         break;
      }
      case ItemTypeEnum::eItemSurface:
      {
         Surface* const wall = static_cast<Surface*>(edit);
         if (!wall->m_d.m_visible)
            break;
         if (boundsOfPoints(wall->GetDragPoints(), wall->m_d.m_heightbottom, wall->m_d.m_heighttop, bmin, bmax, polyArea))
            considerBounds(bmin, bmax, polyArea, "wall '" + wall->GetName() + '\'',
               { wall->m_d.m_topBottomVisible ? wall->m_d.m_szImage : string(), wall->m_d.m_sideVisible ? wall->m_d.m_szSideImage : string() });
         break;
      }
      default: break; // ramps never carried full-table artwork in the corpus, and their outline is a path, not an area
      }
   }

   // 3. Legacy name matches, lowest priority
   for (Texture* const tex : table->m_vimage)
   {
      const string lname = PfLowerCase(tex->m_name);
      if (lname.find("playfield") != string::npos || lname.find("plastic") != string::npos)
         addCandidate(tex->m_name, 0.f, "name match"s);
   }

   vector<PfCandidate> ranked;
   ranked.reserve(candidates.size());
   for (const auto& kv : candidates)
      ranked.push_back(kv.second);
   std::sort(ranked.begin(), ranked.end(), [](const PfCandidate& a, const PfCandidate& b)
   {
      if (a.coverage != b.coverage)
         return a.coverage > b.coverage;
      return (uint64_t)a.tex->m_width * a.tex->m_height > (uint64_t)b.tex->m_width * b.tex->m_height;
   });

   const size_t totalMemMB = PfTotalSystemMemoryMB();
   size_t tableTexBytes = 0;
   for (const Texture* const tex : table->m_vimage)
      tableTexBytes += PfFittedBytes(tex, maxTexDim, tex->IsHDR());
   const size_t tableTexMB = tableTexBytes >> 20;
   PLOGI << "Playfield texture cap: global " << maxTexDim << ", playfield " << playfieldMaxTexDim << ", budget "
         << (budgetMB > 0 ? std::to_string(budgetMB) + " MB" : "unlimited"s) << ", device RAM "
         << (totalMemMB > 0 ? std::to_string(totalMemMB) + " MB" : "unknown"s) << ", table textures at the global cap ~" << tableTexMB << " MB, "
         << ranked.size() << " candidate(s)";
   if (!whateverTheyTake && budgetMB > 0 && totalMemMB > 0 && tableTexMB * 4 > totalMemMB)
   {
      PLOGW << "Playfield texture cap: skipped, this table's textures (~" << tableTexMB << " MB) already exceed a quarter of device RAM (" << totalMemMB << " MB)";
      return selected;
   }

   size_t spentBytes = 0;
   const size_t budgetBytes = (size_t)max(budgetMB, 0) << 20;
   for (const PfCandidate& c : ranked)
   {
      const bool isTablePlayfield = c.coverage >= 2.f;
      const bool granted = (budgetMB <= 0) || isTablePlayfield || (spentBytes + c.extraBytes <= budgetBytes);
      unsigned int w, h;
      PfFittedDims(c.tex, granted ? playfieldMaxTexDim : maxTexDim, w, h);
      std::ostringstream why;
      why << c.via;
      if (c.coverage > 0.f && !isTablePlayfield)
         why << " covering " << std::fixed << std::setprecision(0) << (c.coverage * 100.f) << "% of the table";
      if (granted)
      {
         selected.insert(PfLowerCase(c.tex->m_name));
         spentBytes += c.extraBytes;
         PLOGI << "  + '" << c.tex->m_name << "' " << c.tex->m_width << 'x' << c.tex->m_height << " -> " << w << 'x' << h << " (+" << (c.extraBytes >> 20) << " MB) via " << why.str();
      }
      else
         PLOGI << "  - '" << c.tex->m_name << "' " << c.tex->m_width << 'x' << c.tex->m_height << " stays " << w << 'x' << h << " (+" << (c.extraBytes >> 20)
               << " MB would exceed the " << budgetMB << " MB budget) via " << why.str();
   }
   PLOGI << "Playfield texture cap: " << selected.size() << " of " << ranked.size() << " candidate(s) raised to " << playfieldMaxTexDim << ", +" << (spentBytes >> 20) << " MB"
         << (budgetMB > 0 ? " of the " + std::to_string(budgetMB) + " MB budget" : ""s);
   return selected;
}

// ---------------------------------------------------------------------------------------------------------------------
// Fitting a table's images in the memory that is left
//
// Decoded images wait in memory until something draws them, and are then handed to the GPU all in the first frame. Each is
// there about 2.5 times by then: decoded, uploaded, and with its mipmaps. A table with many large images was ended by iOS at
// that moment, and at every start again, as the list of used images (CacheMode) is only saved when a table closes.
//
// So when that would not fit, each image goes to the GPU as soon as it is decoded, which costs loading time but no detail.
// Should even that be too much, images the table was never seen to draw stay out of memory, and then the others are made
// smaller, those of the playfield last and least (ImageFit.h). A size set for the table itself is never changed.
// Android has a rule of its own, below.
// ---------------------------------------------------------------------------------------------------------------------
namespace
{
   struct TextureFit
   {
      unsigned int maxTexDim;
      unsigned int playfieldMaxTexDim;
      bool uploadOnLoad; // hand each image to the GPU as soon as it is decoded
   };

   // What comes on top of the images: meshes, render targets, script, game. Measured on an iPhone 16e (Dec 2026) with images
   // uploaded one by one: up to 950 MB before the first frame, and up to 1240 MB in the first frames. By then the original
   // image files are freed, which were still there when the images were measured.
   constexpr size_t kTexFitReserveLazy = (size_t)700 << 20;
   constexpr size_t kTexFitReserveLoading = (size_t)1100 << 20;
   constexpr size_t kTexFitReservePlaying = (size_t)1400 << 20;
}

// ---------------------------------------------------------------------------------------------------------------------
// Images a table was never seen to draw. A mod often carries a second set of artwork, a VR room, a cabinet: of one with 2298
// images 584 were ever drawn, after some ten games; the others took 1 GB of the 1.7 at 512. The list of images drawn is saved
// when a table closes (CacheMode), so the first game has all of them. A phone that can not hold them all leaves out the
// others. One that is drawn after all is read from the table's file at that moment, and is on the list from then on.
// On an iPhone 16e the second game of that table loaded 162 images instead of all: 10 s instead of 47, 0.3 GB instead of 2.9.
// ---------------------------------------------------------------------------------------------------------------------
namespace
{
   // Reads single images from the table's file, which stays open from the first one on
   class TableImages final
   {
   public:
      explicit TableImages(const string& filename) : m_filename(filename) { }
      ~TableImages()
      {
         if (m_game)
            m_game->Release();
         if (m_root)
            m_root->Release();
      }

      vector<uint8_t> Read(const int number)
      {
         const std::lock_guard lock(m_mutex);
         if (m_root == nullptr)
         {
            if (FAILED(StgOpenStorage(MakeWString(m_filename).c_str(), nullptr, STGM_TRANSACTED | STGM_READ, nullptr, 0, &m_root)))
            {
               m_root = nullptr;
               return {};
            }
            if (FAILED(m_root->OpenStorage(L"GameStg", nullptr, STGM_DIRECT | STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &m_game)))
               m_game = nullptr;
            IStream* stream;
            if (m_game && SUCCEEDED(m_game->OpenStream(L"Version", nullptr, STGM_DIRECT | STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)))
            {
               ULONG read;
               stream->Read(&m_version, sizeof(int), &read);
               stream->Release();
            }
         }
         IStream* stream;
         if (m_game == nullptr || FAILED(m_game->OpenStream((L"Image" + std::to_wstring(number)).c_str(), nullptr, STGM_DIRECT | STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)))
            return {};
         const std::unique_ptr<Texture> image(Texture::CreateFromStream(stream, m_version, nullptr)); // none of these is a link
         stream->Release();
         return image ? image->TakeSourceData() : vector<uint8_t>();
      }

   private:
      const string m_filename;
      std::mutex m_mutex;
      IStorage* m_root = nullptr;
      IStorage* m_game = nullptr;
      int m_version = CURRENT_FILE_FORMAT_VERSION;
   };
}

// Those that can be left out; none without a list of the ones drawn
static vector<Texture*> SelectNeverDrawn(PinTable* const table, const tinyxml2::XMLElement* const drawnBefore)
{
   vector<Texture*> neverDrawn;
   ankerl::unordered_dense::set<string> drawn;
   if (drawnBefore)
      for (auto node = drawnBefore->FirstChildElement("texture"); node != nullptr; node = node->NextSiblingElement())
         if (const char* const name = node->GetText(); name != nullptr)
            drawn.insert(name);
   if (drawn.empty())
      return neverDrawn;
   // Read again and again (the score's reels, see ReelDmd) or by others than the renderer
   ankerl::unordered_dense::set<string> needed { PfLowerCase(table->m_image) };
   for (IEditable* const edit : table->m_vedit)
      if (edit->GetItemType() == ItemTypeEnum::eItemDispReel)
         needed.insert(PfLowerCase(static_cast<DispReel*>(edit)->m_d.m_szImage));
   for (Texture* const tex : table->m_vimage)
      if (!drawn.contains(tex->m_name) && !needed.contains(PfLowerCase(tex->m_name)) && tex->m_numberInTable >= 0 && !table->GetImageLink(tex))
         neverDrawn.push_back(tex);
   return neverDrawn;
}

static void SetAside(const PinTable* const table, const vector<Texture*>& images, const TextureFit& fit, const ankerl::unordered_dense::set<string>& playfieldClassImages)
{
   if (images.empty())
      return;
   const auto read = std::make_shared<const Texture::ReadFromTable>([file = std::make_shared<TableImages>(table->m_filename)](const int number) { return file->Read(number); });
   for (Texture* const tex : images)
      tex->SetAside(read, playfieldClassImages.contains(PfLowerCase(tex->m_name)) ? fit.playfieldMaxTexDim : fit.maxTexDim);
}

#if !defined(__ANDROID__)
static TextureFit FitTexturesToMemory(PinTable* const table, const unsigned int maxTexDim, const unsigned int playfieldMaxTexDim, ankerl::unordered_dense::set<string>& playfieldClassImages, const tinyxml2::XMLElement* const drawnBefore)
{
   TextureFit fit { maxTexDim, playfieldMaxTexDim, false };
   size_t available = AvailableMemory();
   const int firstStep = table->m_settings.GetPlayer_TexFitStep();
   if (available == 0 && firstStep == 0)
      return fit;

   // Without a higher cap for the playfield, its image still is the last to be made smaller
   if (playfieldMaxTexDim <= maxTexDim)
   {
      fit.playfieldMaxTexDim = maxTexDim;
      playfieldClassImages.clear();
      if (!table->m_image.empty())
         playfieldClassImages.insert(PfLowerCase(table->m_image));
   }

   auto size = [&](const unsigned int dim, const unsigned int playfieldDim)
   {
      size_t total = 0;
      for (const Texture* const tex : table->m_vimage)
         total += PfFittedBytes(tex, playfieldClassImages.contains(PfLowerCase(tex->m_name)) ? playfieldDim : dim, tex->IsHDR());
      return total;
   };

   size_t files = 0;
   for (const Texture* const tex : table->m_vimage)
      files += tex->GetFileSize();
   // Their files leave the memory once the table is drawn
   auto reserve = [&files]() { return max(kTexFitReserveLoading, kTexFitReservePlaying - min(files, kTexFitReservePlaying)); };

   const size_t whole = size(maxTexDim, fit.playfieldMaxTexDim);
   PLOGI << "Images: " << table->m_vimage.size() << ", ~" << (whole >> 20) << " MB at " << maxTexDim << " (playfield " << fit.playfieldMaxTexDim << "); " << (available >> 20) << " MB of memory left";
   if (firstStep == 0 && whole / 2 * 5 + kTexFitReserveLazy <= available)
      return fit;
   fit.uploadOnLoad = true;

   if (maxTexDim != (unsigned int)g_pvp->m_settings.GetPlayer_MaxTexDimension())
   {
      PLOGI << "Images: uploaded one by one; their size is set for this table";
      return fit;
   }

   // As long as all of them fit as they are, none is left out: one that is drawn for the first time would hold up the game
   vector<Texture*> neverDrawn;
   if (firstStep > 0 || whole + reserve() > available)
      neverDrawn = SelectNeverDrawn(table, drawnBefore);
   const ankerl::unordered_dense::set<const Texture*> leftOut(neverDrawn.begin(), neverDrawn.end());
   vector<::ImageFit::Image> images, notLoaded;
   for (const Texture* const tex : table->m_vimage)
      (leftOut.contains(tex) ? notLoaded : images).push_back({ tex->m_width, tex->m_height, tex->IsHDR(), playfieldClassImages.contains(PfLowerCase(tex->m_name)) });
   for (const Texture* const tex : neverDrawn)
   {
      files -= tex->GetFileSize();
      if (available != 0)
         available += tex->GetFileSize();
   }

   const ::ImageFit::Sizes sizes = ::ImageFit::Choose(images, available, firstStep, maxTexDim, fit.playfieldMaxTexDim, reserve() + ::ImageFit::RoomFor(notLoaded));
   fit.maxTexDim = sizes.dim;
   fit.playfieldMaxTexDim = sizes.artDim == 0 ? 16384 : sizes.artDim;
   SetAside(table, neverDrawn, fit, playfieldClassImages);
   PLOGI << "Images: " << images.size() << " uploaded one by one, " << neverDrawn.size() << " never drawn and left out; ~" << (sizes.bytes >> 20) << " MB at " << fit.maxTexDim << " (playfield "
         << fit.playfieldMaxTexDim << ")" << (firstStep > 0 ? ", first step " + std::to_string(firstStep) : ""s);
   return fit;
}
#else

// ---------------------------------------------------------------------------------------------------------------------
// Android: only for a table the app sets a first step for, as Android ended it while it loaded. What is free is told for the
// whole device there, and Android frees more by ending other apps: a phone with little free would show many tables with
// smaller images that load well as they are.
//
// First, images this table was never seen to draw are not loaded. Then the others are made smaller, the playfield and the
// plastics last (ImageFit.h).
// ---------------------------------------------------------------------------------------------------------------------
static TextureFit FitTexturesToMemory(PinTable* const table, const unsigned int maxTexDim, const unsigned int playfieldMaxTexDim, ankerl::unordered_dense::set<string>& playfieldClassImages, const tinyxml2::XMLElement* const drawnBefore)
{
   TextureFit fit { maxTexDim, playfieldMaxTexDim, false };
   const int firstStep = table->m_settings.GetPlayer_TexFitStep();
   if (firstStep == 0)
      return fit;
   if (maxTexDim != (unsigned int)g_pvp->m_settings.GetPlayer_MaxTexDimension())
   {
      PLOGI << "Images: their size is set for this table";
      return fit;
   }

   // Without a higher cap of its own (0, or a lower one) the art has the one of all images; 0 there: no cap
   const unsigned int artMaxTexDim = maxTexDim == 0 ? 0 : max(playfieldMaxTexDim, maxTexDim);
   // Chosen by the least they get, and whatever that takes: what they get in the end is part of the choice below
   playfieldClassImages = SelectPlayfieldClassImages(table, ::ImageFit::kSmallest, artMaxTexDim == 0 ? ::ImageFit::kSmallestArt : min(artMaxTexDim, ::ImageFit::kSmallestArt), true);

   const vector<Texture*> notDrawn = SelectNeverDrawn(table, drawnBefore);
   const ankerl::unordered_dense::set<const Texture*> leftOut(notDrawn.begin(), notDrawn.end());
   size_t available = AvailableMemory();
   if (available != 0)
      for (const Texture* const tex : notDrawn)
         available += tex->GetFileSize();
   vector<::ImageFit::Image> images;
   for (const Texture* const tex : table->m_vimage)
      if (!leftOut.contains(tex))
         images.push_back({ tex->m_width, tex->m_height, tex->IsHDR(), playfieldClassImages.contains(PfLowerCase(tex->m_name)) });

   const ::ImageFit::Sizes sizes = ::ImageFit::Choose(images, available, firstStep, maxTexDim, artMaxTexDim);
   fit.maxTexDim = sizes.dim;
   fit.playfieldMaxTexDim = sizes.artDim == 0 ? 16384 : sizes.artDim;
   SetAside(table, notDrawn, fit, playfieldClassImages);
   PLOGI << "Images: " << images.size() << " of " << table->m_vimage.size() << " loaded, the others were never drawn; ~" << (sizes.bytes >> 20) << " MB at " << fit.maxTexDim << " (playfield "
         << fit.playfieldMaxTexDim << "), first step " << firstStep << ", " << (available >> 20) << " MB of memory left";
   return fit;
}
#endif

Player::Player(PinTable *const table, const int playMode)
   : m_ptable(table)
   , m_backglassOutput(VPXWindowId::VPXWINDOW_Backglass)
   , m_scoreViewOutput(VPXWindowId::VPXWINDOW_ScoreView)
   , m_topperOutput(VPXWindowId::VPXWINDOW_Topper)
   , m_audioPlayer(std::make_unique<VPX::AudioPlayer>(
        table->m_settings.GetPlayer_SoundDeviceBG(), table->m_settings.GetPlayer_SoundDevice(), static_cast<VPX::SoundConfigTypes>(table->m_settings.GetPlayer_Sound3D())))
   , m_resURIResolver(MsgPI::MsgPluginManager::GetInstance().GetMsgAPI(), VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), true, true, true, true)
{
   // For the time being, lots of access are made through the global singleton, so ensure we are unique, and define it as soon as needed
   assert(g_pplayer == nullptr);
   g_pplayer = this;

   m_logicProfiler.NewFrame(0);
   m_renderProfiler = new FrameProfiler();
   m_renderProfiler->NewFrame(0);
   g_frameProfiler = &m_logicProfiler;

   m_progressDialog.Create(g_pvp->GetHwnd());
   m_progressDialog.ShowWindow(g_pvp->m_open_minimized ? SW_HIDE : SW_SHOWNORMAL);

   m_progressDialog.SetProgress("Creating Player..."s, 1);

#if !(defined(_M_IX86) || defined(_M_X64) || defined(_M_AMD64) || defined(__i386__) || defined(__i386) || defined(__i486__) || defined(__i486) || defined(i386) || defined(__ia64__) || defined(__x86_64__))
   constexpr int denormalBitMask = 1 << 24;
   int status_word;
#if defined(__aarch64__)
   asm volatile("mrs %x[status_word], FPCR" : [status_word] "=r"(status_word));
   status_word |= denormalBitMask;
   asm volatile("msr FPCR, %x[src]" : : [src] "r"(status_word));
#elif defined(__arm__)
   asm volatile("vmrs %[status_word], FPSCR" : [status_word] "=r"(status_word));
   status_word |= denormalBitMask;
   asm volatile("vmsr FPSCR, %[src]" : : [src] "r"(status_word));
#else
   #pragma message ( "Warning: No CPU float ignore denorm implemented" )
#endif
#else
   {
      init_cpu_detection
      // check for SSE and exit if not available, as some code relies on it by now
      if (detect_no_sse) { // No SSE?
         ShowError("SSE is not supported on this processor");
         exit(0);
      }
      // disable denormalized floating point numbers, can be faster on some CPUs (and VP doesn't need to rely on denormals)
      if (detect_sse2) // SSE2?
         _mm_setcsr(_mm_getcsr() | 0x8040); // flush denorms to zero and also treat incoming denorms as zeros
      else
         _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON); // only flush denorms to zero
   }
#endif

   bool useVR = false;
   #if defined(ENABLE_VR) || defined(ENABLE_XR)
      const int vrDetectionMode = m_ptable->m_settings.GetPlayerVR_AskToTurnOn();
      #if defined(ENABLE_XR)
         if (vrDetectionMode != 2) // 2 is VR off (0 is VR on, 1 is autodetect)
         {
            m_vrDevice = new VRDevice();
            if (m_vrDevice->IsOpenXRReady())
            {
               m_vrDevice->SetupHMD();
               if (m_vrDevice->IsOpenXRHMDReady())
                  useVR = true;
               else if (vrDetectionMode == 0) // 0 is VR on
               {
                  while (!m_vrDevice->IsOpenXRHMDReady() && (g_pvp->MessageBox("Retry connection ?", "Connection to VR headset failed", MB_YESNO) == IDYES))
                     m_vrDevice->SetupHMD();
                  useVR = m_vrDevice->IsOpenXRHMDReady();
               }
            }
            else if (vrDetectionMode == 0) // 0 is VR on, tell the user that the choice will not be fullfilled
               ShowError("VR mode activated but OpenXR initialization failed.");
            if (!useVR)
            {
               delete m_vrDevice;
               m_vrDevice = nullptr;
            }
         }
      #elif defined(ENABLE_VR)
         useVR = vrDetectionMode == 2 /* VR Disabled */  ? false : VRDevice::IsVRinstalled();
         if (useVR && (vrDetectionMode == 1 /* VR Autodetect => ask to turn on and adapt accordingly */) && !VRDevice::IsVRturnedOn())
            useVR = g_pvp->MessageBox("VR headset detected but SteamVR is not running.\n\nTurn VR on?", "VR Headset Detected", MB_YESNO) == IDYES;
         m_vrDevice = useVR ? new VRDevice() : nullptr;
      #endif
   #endif

   #ifdef ENABLE_DX9
   const StereoMode stereo3D = STEREO_OFF;
   #else
   const StereoMode stereo3D = useVR ? STEREO_VR : m_ptable->m_settings.GetPlayer_Stereo3D();
   #endif

   m_capExtDMD = (stereo3D == STEREO_VR) && m_ptable->m_settings.GetPlayer_CaptureExternalDMD();
   m_capPUP = (stereo3D == STEREO_VR) && m_ptable->m_settings.GetPlayer_CapturePUP();
   m_headTracking = (stereo3D == STEREO_VR) ? false : m_ptable->m_settings.GetPlayer_BAMHeadTracking();
   m_detectScriptHang = m_ptable->m_settings.GetPlayer_DetectHang();

   m_NudgeShake = m_ptable->m_settings.GetPlayer_NudgeStrength();

   m_minphyslooptime = m_ptable->m_settings.GetPlayer_MinPhysLoopTime();

   PLOGI << "Creating main window"; // For profiling
   {
      #if defined(_MSC_VER) && !defined(__STANDALONE__)
         WNDCLASS wc = {};
         wc.hInstance = g_pvp->theInstance;
         #ifdef _UNICODE
         wc.lpfnWndProc = ::DefWindowProcW;
         #else
         wc.lpfnWndProc = ::DefWindowProcA;
         #endif
         wc.lpszClassName = WIN32_PLAYER_WND_CLASSNAME;
         wc.hIcon = LoadIcon(g_pvp->theInstance, MAKEINTRESOURCE(IDI_TABLE));
         wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
         ::RegisterClass(&wc);
         SDL_RegisterApp(WIN32_PLAYER_WND_CLASSNAME, 0, g_pvp->theInstance);
      #endif
      
      const Settings& settings = g_pvp->m_settings; // Always use main application settings (not overridable per table)
      m_playfieldWnd = new VPX::Window("Visual Pinball Player"s, settings, stereo3D == STEREO_VR ? VPXWindowId::VPXWINDOW_VRPreview : VPXWindowId::VPXWINDOW_Playfield);
      g_pvp->ShowWindow(SW_HIDE);

      const float pfRefreshRate = m_playfieldWnd->GetRefreshRate();
      m_maxFramerate = static_cast<float>(m_ptable->m_settings.GetPlayer_MaxFramerate());
      if(m_maxFramerate > 0.f && m_maxFramerate < 24.f) // at least 24 fps
         m_maxFramerate = 24.f;
      if (m_maxFramerate < 0.f) // Negative is display refresh rate
         m_maxFramerate = pfRefreshRate;
      if (m_maxFramerate == 0.f) // 0 is unbound refresh rate
         m_maxFramerate = 10000.f;
      m_videoSyncMode = static_cast<VideoSyncMode>(m_ptable->m_settings.GetPlayer_SyncMode());
      m_timerThrottleMs = m_ptable->m_settings.GetPlayer_TimerThrottleMs();
      if (m_videoSyncMode != VideoSyncMode::VSM_NONE)
      {
         if (m_maxFramerate > pfRefreshRate)
            // User requested a max framerate above display rate but using VSync => limit to display refresh rate
            m_maxFramerate = pfRefreshRate;
         else if (m_maxFramerate < pfRefreshRate)
         {
            // User requested a max framerate below display rate but using VSync => limit to an integral division of the display refresh rate (keeping the FPS above 24FPS)
            float divider = 1.f;
            while ((m_maxFramerate * divider > pfRefreshRate) && (24.f * divider <= pfRefreshRate))
               divider += 1.f;
            m_maxFramerate = pfRefreshRate / divider;
         }
      }
      if (stereo3D == STEREO_VR)
      {
         // Disable VSync for VR (sync is performed by the OpenVR runtime)
         m_videoSyncMode = VideoSyncMode::VSM_NONE;
         m_maxFramerate = 10000.f;
      }
#ifdef __ANDROID__
      // Mobile clamp applied AFTER the vsync-divisor block — the existing divider loop
      // (see above: `while (m_maxFramerate * divider > pfRefreshRate)`) is inverted and
      // will snap the clamp back up to the panel refresh (120Hz). We override last so our cap wins.
      // 120Hz panels running a 97%-GPU pinball scene burn heat for frames the small screen
      // can't reliably resolve, then thermal throttle drags sustained fps below 30.
      // Honor explicit "Uncapped" request: MaxFramerate=0 was normalized to 10000 above.
      if (m_maxFramerate < 10000.f)
         m_maxFramerate = min(m_maxFramerate, 60.f);
#endif
      assert(24.f <= m_maxFramerate && m_maxFramerate <= 10000.f); // We guarantee a target framerate from 24 FPS to unbound, expressed as 10000 FPS
      PLOGI << "Synchronization mode: " << m_videoSyncMode << " with maximum FPS: " << m_maxFramerate << ", display FPS: " << pfRefreshRate;
   }

   // FIXME remove or at least move legacy ushock to a plugin
   ushock_output_init();

   // General player initialization

   TRACE_FUNCTION();

   PLOGI << "Initializing player"; // For profiling

   set_lowest_possible_win_timer_resolution();

   m_progressDialog.SetProgress("Initializing Visuals..."s, 10);

   m_PlayMusic = m_ptable->m_settings.GetPlayer_PlayMusic();
   m_PlaySound = m_ptable->m_settings.GetPlayer_PlaySound();
   m_MusicVolume = m_ptable->m_settings.GetPlayer_MusicVolume();
   m_SoundVolume = m_ptable->m_settings.GetPlayer_SoundVolume();
   m_PinmameVolume = m_ptable->m_settings.GetPlayer_PinmameVolume();
   UpdateVolume();

   //

   PLOGI << "Initializing renderer (global states & resources)"; // For profiling

   if (ViewSetup &viewSetup = m_ptable->GetViewSetup(); viewSetup.mMode == VLM_WINDOW)
      viewSetup.SetWindowModeFromSettings(m_ptable);

   try
   {
      m_renderer = new Renderer(m_ptable, m_playfieldWnd, m_videoSyncMode, stereo3D);
   }
   catch (HRESULT hr)
   {
      char szFoo[64];
      sprintf_s(szFoo, sizeof(szFoo), "Renderer initialization error code: %x", hr);
      ShowError(szFoo);
      throw hr;
   }

   m_backglassOutput.SetMode(m_ptable->m_settings, static_cast<RenderOutput::OutputMode>(m_ptable->m_settings.GetWindow_Mode(VPXWindowId::VPXWINDOW_Backglass)));
   m_scoreViewOutput.SetMode(m_ptable->m_settings, static_cast<RenderOutput::OutputMode>(m_ptable->m_settings.GetWindow_Mode(VPXWindowId::VPXWINDOW_ScoreView)));
#if VPX_PHONE
   // On a phone, the app controls ScoreView layout via ToggleScoreView() after playback starts.
   // Hide it until then to prevent a flash from the large default embedded dimensions.
   if (m_scoreViewOutput.GetMode() == RenderOutput::OM_EMBEDDED)
   {
      m_scoreViewOutput.SetPos(0, -100);
      m_scoreViewOutput.SetWidth(1);
      m_scoreViewOutput.SetHeight(1);
   }
#endif
   m_topperOutput.SetMode(m_ptable->m_settings, static_cast<RenderOutput::OutputMode>(m_ptable->m_settings.GetWindow_Mode(VPXWindowId::VPXWINDOW_Topper)));
   #if defined(ENABLE_BGFX)
   if (m_vrDevice == nullptr) // Ancillary windows are not yet supported while in VR mode
   {
      if (m_backglassOutput.GetMode() == VPX::RenderOutput::OM_WINDOW)
         m_renderer->m_renderDevice->AddWindow(m_backglassOutput.GetWindow());
      if (m_scoreViewOutput.GetMode() == VPX::RenderOutput::OM_WINDOW)
         m_renderer->m_renderDevice->AddWindow(m_scoreViewOutput.GetWindow());
      if (m_topperOutput.GetMode() == VPX::RenderOutput::OM_WINDOW)
         m_renderer->m_renderDevice->AddWindow(m_topperOutput.GetWindow());
   }
   #endif

   // Disable static prerendering for VR and legacy headtracking (this won't be reenabled)
   if (m_headTracking || (stereo3D == STEREO_VR))
      m_renderer->DisableStaticPrePass(true);

   m_renderer->m_renderDevice->m_vsyncCount = 1;

   PLOGI << "Initializing inputs & implicit objects"; // For profiling

   Ball::ResetBallIDCounter();

   // Add a playfield primitive if it is missing
   bool hasExplicitPlayfield = false;
   for (size_t i = 0; i < m_ptable->m_vedit.size(); i++)
   {
      const IEditable *const pedit = m_ptable->m_vedit[i];
      if (pedit->GetItemType() == ItemTypeEnum::eItemPrimitive && ((const Primitive *)pedit)->IsPlayfield())
      {
         hasExplicitPlayfield = true;
         break;
      }
   }
   if (!hasExplicitPlayfield)
   {
      m_implicitPlayfieldMesh = (Primitive *)EditableRegistry::CreateAndInit(ItemTypeEnum::eItemPrimitive, m_ptable, 0, 0);
      if (m_implicitPlayfieldMesh)
      {
         m_implicitPlayfieldMesh->SetName("playfield_mesh"s);
         m_implicitPlayfieldMesh->m_backglass = false;
         m_implicitPlayfieldMesh->m_d.m_staticRendering = true;
         m_implicitPlayfieldMesh->m_d.m_reflectionEnabled = true;
         m_implicitPlayfieldMesh->m_d.m_collidable = false;
         m_implicitPlayfieldMesh->m_d.m_toy = true;
         m_implicitPlayfieldMesh->m_d.m_use3DMesh = true;
         m_implicitPlayfieldMesh->m_d.m_vSize.Set(1.0f, 1.0f, 1.0f);
         m_implicitPlayfieldMesh->m_d.m_depthBias = 100000.0f; // Draw before the other objects
         m_implicitPlayfieldMesh->m_mesh.m_vertices.resize(4);
         m_implicitPlayfieldMesh->m_d.m_disableLightingBelow = 1.0f;
         for (unsigned int y = 0; y <= 1; ++y)
            for (unsigned int x = 0; x <= 1; ++x)
            {
               const unsigned int offs = x + y * 2;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].x = (x & 1) ? m_ptable->m_right : m_ptable->m_left;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].y = (y & 1) ? m_ptable->m_bottom : m_ptable->m_top;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].z = 0.0f;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].tu = (x & 1) ? 1.f : 0.f;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].tv = (y & 1) ? 1.f : 0.f;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].nx = 0.f;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].ny = 0.f;
               m_implicitPlayfieldMesh->m_mesh.m_vertices[offs].nz = 1.f;
            }
         m_implicitPlayfieldMesh->m_mesh.m_indices.resize(6);
         m_implicitPlayfieldMesh->m_mesh.m_indices[0] = 0;
         m_implicitPlayfieldMesh->m_mesh.m_indices[1] = 1;
         m_implicitPlayfieldMesh->m_mesh.m_indices[2] = 2;
         m_implicitPlayfieldMesh->m_mesh.m_indices[3] = 2;
         m_implicitPlayfieldMesh->m_mesh.m_indices[4] = 1;
         m_implicitPlayfieldMesh->m_mesh.m_indices[5] = 3;
         m_implicitPlayfieldMesh->m_mesh.m_validBounds = false;
         m_ptable->m_vedit.push_back(m_implicitPlayfieldMesh);
         m_ptable->m_undo.Undo(true);
      }
   }

   // Adjust the implicit playfield reflection probe
   RenderProbe *pf_reflection_probe = m_ptable->GetRenderProbe(RenderProbe::PLAYFIELD_REFLECTION_RENDERPROBE_NAME);
   if (pf_reflection_probe)
   {
      constexpr vec4 plane{0.f, 0.f, 1.f, 0.f};
      pf_reflection_probe->SetReflectionPlane(plane);
   }

   // Tournament games (Pocket Pinball tournaments, part 4, 3.7): the input lock,
   // and the table's authored difficulty instead of a per-table override.
   const bool tournamentLock = !IsEditorMode() && m_ptable->m_settings.GetStandalone_TournamentLock();
   m_pininput.SetTournamentLock(tournamentLock);
   if (tournamentLock)
      m_ptable->m_globalDifficulty = m_ptable->m_difficulty;

   PLOGI << "Initializing physics"; // For profiling
   m_progressDialog.SetProgress("Initializing Physics..."s, 30);
   // Need to set timecur here, for init functions that set timers
   m_time_sec = 0.0;
   m_time_msec = m_last_frame_time_msec = 0;
   m_physics = new PhysicsEngine(m_ptable);
   const float minSlope = (m_ptable->m_overridePhysics ? m_ptable->m_fOverrideMinSlope : m_ptable->m_angletiltMin);
   const float maxSlope = (m_ptable->m_overridePhysics ? m_ptable->m_fOverrideMaxSlope : m_ptable->m_angletiltMax);
   const float slope = lerp(minSlope, maxSlope, m_ptable->m_globalDifficulty);
   m_physics->SetGravity(slope, m_ptable->m_overridePhysics ? m_ptable->m_fOverrideGravityConstant : m_ptable->m_Gravity);

   const string replayFile = g_pvp->GetPrefPath() + "replays" + PATH_SEPARATOR_CHAR + m_ptable->m_settings.GetStandalone_ReplayFile();
   if (!IsEditorMode() && m_ptable->m_settings.GetStandalone_ReplayPlayback())
   {
      m_replayPlayer = new ReplayPlayer(this, replayFile);
      if (!m_replayPlayer->IsLoaded())
      { // fall back to a normal live game when there is no recording to play
         delete m_replayPlayer;
         m_replayPlayer = nullptr;
      }
   }

   // Recording and the ghost overlay only make sense for a live game
   if (!IsEditorMode() && m_replayPlayer == nullptr && m_ptable->m_settings.GetStandalone_ReplayRecord())
      m_replayRecorder = new ReplayRecorder(this, g_pvp->GetPrefPath() + "replays" + PATH_SEPARATOR_CHAR + "last-session.vpr");

   if (!IsEditorMode() && m_replayPlayer == nullptr && m_ptable->m_settings.GetStandalone_ReplayGhost())
      m_replayGhost = new ReplayGhost(this, replayFile);

   if (!IsEditorMode() && m_replayPlayer == nullptr)
      VersusLink::Create(this);

   InitFPS();

   //----------------------------------------------------------------------------------

   // We need to initialize the perf counter before creating the UI which uses it
   wintimer_init();
   m_liveUI = new LiveUI(m_renderer->m_renderDevice);
   m_liveUI->m_ballControl.LoadSettings(m_ptable->m_settings);

   m_ptable->m_tblMirrorEnabled = m_ptable->m_settings.GetPlayer_Mirror();
   #ifndef __STANDALONE__
   {
      const int vkLeftFlip = m_pininput.GetWindowVirtualKeyForAction(m_pininput.GetLeftFlipperActionId());
      const int vkRightFlip = m_pininput.GetWindowVirtualKeyForAction(m_pininput.GetRightFlipperActionId());
      const bool leftFlipPressed = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) || ((vkLeftFlip != ~0u) && (GetAsyncKeyState(vkLeftFlip) & 0x8000));
      const bool rightFlipPressed = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) || ((vkRightFlip != ~0u) && (GetAsyncKeyState(vkRightFlip) & 0x8000));

      // if both flippers are hold, then mirror table
      if (leftFlipPressed && rightFlipPressed)
      {
         PLOGI << "Both flipper buttons detected as pressed during load, enabling table mirroring";
         m_ptable->m_tblMirrorEnabled = true;
      }

      // if left flipper is hold during load, then swap DT/FS view (for quick testing)
      if (m_ptable->GetViewMode() != BG_FSS && !m_ptable->m_tblMirrorEnabled && leftFlipPressed)
      {
         PLOGI << "Left flipper button detected as pressed during load, swapping playfield/backglass view";
         switch (m_ptable->GetViewMode())
         {
         case BG_DESKTOP: m_ptable->SetViewSetupOverride(BG_FSS); break;
         case BG_FSS: m_ptable->SetViewSetupOverride(BG_DESKTOP); break;
         default: break;
         }
      }
   }
   #endif

   if (m_ptable->m_tblMirrorEnabled)
   {
      m_audioPlayer->SetMirrored(true);
      int rotation = (int)(m_ptable->GetViewSetup().GetRotation(m_renderer->m_stereo3D, m_playfieldWnd->GetWidth(), m_playfieldWnd->GetHeight())) / 90;
      m_renderer->GetMVP().SetFlip(rotation == 0 || rotation == 2 ? ModelViewProj::FLIPX : ModelViewProj::FLIPY);
   }

   m_progressDialog.SetProgress("Loading Textures..."s, 50);

   {
      tinyxml2::XMLDocument xmlDoc;
      tinyxml2::XMLElement *preloadCache = nullptr;
      if ((m_ptable->m_settings.GetPlayer_CacheMode() > 0) && FileExists(m_ptable->m_filename))
      {
         try
         {
            string dir = g_pvp->GetPrefPath() + "Cache" + PATH_SEPARATOR_CHAR + m_ptable->m_title + PATH_SEPARATOR_CHAR;
            std::filesystem::create_directories(std::filesystem::path(dir));
            string path = dir + "used_textures.xml";
            if (FileExists(path))
            {
               PLOGI << "Texture cache found at " << path;
               std::stringstream buffer;
               std::ifstream myFile(path);
               buffer << myFile.rdbuf();
               myFile.close();
               const string xml = buffer.str();
               if (xmlDoc.Parse(xml.c_str()) == tinyxml2::XML_SUCCESS)
                  preloadCache = xmlDoc.FirstChildElement("textures");
            }
         }
         catch (...) // something failed while trying to preload images
         {
            PLOGE << "Failed to load texture preload cache";
         }
      }

      std::mutex mutex;
      int nLoadInProgress = 0;
      size_t estimatedInProgressMem = 0; // Track estimated memory of all in-progress loads
      vector<Texture *> failedPreloads;
      unsigned int maxTexDim = static_cast<unsigned int>(m_ptable->m_settings.GetPlayer_MaxTexDimension());
      unsigned int playfieldMaxTexDim = static_cast<unsigned int>(m_ptable->m_settings.GetPlayer_PlayfieldMaxTexDimension());
      // Images that carry the on-table artwork (the table's playfield image, the full-table layers drawn over it,
      // VLM bake atlases, legacy 'playfield'/'plastic' names) may use the higher playfield cap, within the memory
      // budget. Selected once here by geometry, see SelectPlayfieldClassImages.
      ankerl::unordered_dense::set<string> playfieldClassImages = SelectPlayfieldClassImages(m_ptable, maxTexDim, playfieldMaxTexDim);
      const TextureFit fit = FitTexturesToMemory(m_ptable, maxTexDim, playfieldMaxTexDim, playfieldClassImages, preloadCache);
      maxTexDim = fit.maxTexDim;
      playfieldMaxTexDim = fit.playfieldMaxTexDim;
      // The images that are used as they are, without sRGB conversion: an upload of the other kind would be of no use
      ankerl::unordered_dense::set<string> linearImages;
      if (fit.uploadOnLoad)
      {
         linearImages.insert(PfLowerCase(m_ptable->m_imageColorGrade));
         for (IEditable *const edit : m_ptable->m_vedit)
            if (edit->GetItemType() == ItemTypeEnum::eItemPrimitive)
               linearImages.insert(PfLowerCase(static_cast<Primitive *>(edit)->m_d.m_szNormalMap));
      }
      m_renderer->m_renderDevice->m_mipmapsOnUpload = fit.uploadOnLoad;
      auto loadImage = [maxTexDim, playfieldMaxTexDim, &playfieldClassImages, &fit, &linearImages, &mutex, &nLoadInProgress, &estimatedInProgressMem, preloadCache, this, &failedPreloads](Texture *image, bool resizeOnLowMem)
      {
         bool readyToLoad = false;
         const size_t neededMem = image->GetEstimatedGPUSize() * 3; // 3x: image loader + BaseTexture + rendering API copy
         while (!readyToLoad)
         {
            {
               const std::lock_guard<std::mutex> lock(mutex);
               if (nLoadInProgress == 0)
                  readyToLoad = true;
               else
               {
                  #ifdef _MSC_VER
                     MEMORYSTATUSEX statex;
                     statex.dwLength = sizeof(statex);
                     GlobalMemoryStatusEx(&statex);
                     readyToLoad = statex.ullAvailPhys > neededMem;
                  #elif defined(__ANDROID__)
                     // Use /proc/meminfo for available memory on Android
                     // MemAvailable is the best estimate of memory available without swapping
                     size_t availMem = 0;
                     FILE* f = fopen("/proc/meminfo", "r");
                     if (f) {
                        char line[256];
                        while (fgets(line, sizeof(line), f)) {
                           if (strncmp(line, "MemAvailable:", 13) == 0) {
                              unsigned long kB = 0;
                              sscanf(line + 13, " %lu", &kB);
                              availMem = (size_t)kB * 1024;
                              break;
                           }
                        }
                        fclose(f);
                     }
                     // Account for in-progress loads that haven't been reflected in /proc/meminfo yet
                     // Without this, all threads pass the check before any allocate, causing OOM
                     readyToLoad = availMem > (neededMem + estimatedInProgressMem);
                  #elif defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
                     // Same gate as Android, from the app's own memory limit: without it every core decodes a large image at
                     // once and an iPad runs out (a failed allocation in BaseTexture::Create). 0 means unknown (simulator): no gate.
                     const size_t availMem = os_proc_available_memory();
                     readyToLoad = (availMem == 0) || (availMem > (neededMem + estimatedInProgressMem));
                  #else
                     readyToLoad = true;
                  #endif
               }
               if (readyToLoad)
               {
                  nLoadInProgress++;
                  estimatedInProgressMem += neededMem;
               }
            }
            if (!readyToLoad)
               std::this_thread::sleep_for(std::chrono::milliseconds(100));
            else
            {
               unsigned int imgMaxTexDim = maxTexDim;
               if (playfieldMaxTexDim > maxTexDim && !playfieldClassImages.empty())
               {
                  string lname = image->m_name;
                  std::transform(lname.begin(), lname.end(), lname.begin(), [](unsigned char c){ return (char)::tolower(c); });
                  if (playfieldClassImages.find(lname) != playfieldClassImages.end())
                     imgMaxTexDim = playfieldMaxTexDim;
               }
               const auto buffer = image->GetRawBitmap(resizeOnLowMem, imgMaxTexDim);
               const std::lock_guard<std::mutex> lock(mutex);
               if (buffer)
               {
                  image->IsOpaque();
                  bool uploaded = false;
                  if (preloadCache)
                     for (auto node = preloadCache->FirstChildElement("texture"); node != nullptr; node = node->NextSiblingElement())
                     {
                        bool linearRGB = false;
                        const char *name = node->GetText();
                        if (name != nullptr && image->m_name == name && node->QueryBoolAttribute("linear", &linearRGB) == tinyxml2::XML_SUCCESS)
                        {
                           #ifdef ENABLE_OPENGL
                           // Uploading texture in OpenGL uses the state machine which will be wrong if done concurrently
                           const std::lock_guard<std::mutex> lock2(mutex);
                           #endif
                           m_renderer->m_renderDevice->UploadTexture(image, linearRGB);
                           uploaded = true;
                           break;
                        }
                     }
                  if (!uploaded && fit.uploadOnLoad && !resizeOnLowMem)
                  {
                     m_renderer->m_renderDevice->UploadTexture(image, linearImages.contains(PfLowerCase(image->m_name)));
                     uploaded = true;
                  }
                  if (!uploaded)
                  {
                     // We could upload all images, but this would need support for dynamic change of 'force linear' and would lead to load all VR textures on lower end systems
                     // Instead we register it to the texture manager that will hold a strong reference and upload when needed
                     m_renderer->m_renderDevice->m_texMan.AddPendingUpload(image);
                  }
                  if ((image->m_width > buffer->width()) || (image->m_height > buffer->height()))
                  {
                     // A proportional resize to the cap always leaves the shorter side below the cap, so compare the
                     // LARGER side against what the cap should have produced. Only a result smaller than that means the
                     // loader had to shrink further because memory ran out.
                     const unsigned int srcMax = max(image->m_width, image->m_height);
                     const unsigned int expectedMax = (imgMaxTexDim == 0) ? srcMax : min(srcMax, imgMaxTexDim);
                     const bool isError = max(buffer->width(), buffer->height()) < expectedMax;
                     PLOG(isError ? plog::Severity::error : plog::Severity::warning) << "Image '" << image->m_name << "' was downsized from "
                           << image->m_width << 'x' << image->m_height << " to " << buffer->width() << 'x' << buffer->height()
                           << (isError ? " due to low memory" : (imgMaxTexDim == maxTexDim ? " to fit the global texture cap " : " to fit the playfield texture cap ")) << (isError ? "" : std::to_string(imgMaxTexDim));
                     if (isError)
                        m_liveUI->PushNotification("Image '" + image->m_name + "' was downsized due to low memory", 5000);
                  }
                  // PLOGI << "Image '" << image->m_name << "' loaded to " << (uploaded ? "GPU" : "RAM");
#if defined(__ANDROID__)
               // MEM_LOG("Loaded '%s' (%zux%zu, ~%zuMB needed) | AvailMem: %zuMB | InProgress: %d (~%zuMB)",
               //    image->m_name.c_str(), (size_t)image->m_width, (size_t)image->m_height, neededMem / (1024*1024),
               //    getAvailableMemoryMB(), nLoadInProgress, estimatedInProgressMem / (1024*1024));
#endif
               }
               else if (resizeOnLowMem)
               {
                  PLOGE << "Image '" << image->m_name << "' could not be loaded, skipping it";
#if defined(__ANDROID__)
               MEM_LOG("FAILED to load '%s' (~%zuMB needed) | AvailMem: %zuMB",
                  image->m_name.c_str(), neededMem / (1024*1024), getAvailableMemoryMB());
#endif
                  m_liveUI->PushNotification("Image '" + image->m_name + "' could not be loaded", 5000);
                  m_renderer->m_renderDevice->m_texMan.AddPlaceHolder(image);
               }
               else
               {
                  failedPreloads.push_back(image);
               }
            }
         }
         {
            const std::lock_guard<std::mutex> lock(mutex);
            nLoadInProgress--;
            estimatedInProgressMem -= neededMem;
         }
      };

      // Try to load all image concurrently. Note that this dramatically increases the amount of temporary memory needed, especially if Max Texture Dimension is set (as then all the additional conversion/rescale mem is also needed 'in parallel')
      #ifdef ENABLE_BGFX
      m_renderer->m_renderDevice->m_frameMutex.unlock();
      #endif
#if defined(__ANDROID__) || (defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS)
      // Cap threads to reduce peak memory from parallel texture decoding
      const int nThreads = min(g_pvp->GetLogicalNumberOfProcessors(), 4);
      // MEM_LOG("=== TEXTURE LOADING START === %zu images, %d threads (capped from %d) | AvailMem: %zuMB",
      //    m_ptable->m_vimage.size(), nThreads, g_pvp->GetLogicalNumberOfProcessors(), getAvailableMemoryMB());
#else
      const int nThreads = g_pvp->GetLogicalNumberOfProcessors();
#endif
      ThreadPool pool(nThreads);
      for (auto image : m_ptable->m_vimage)
         if (!image->IsSetAside())
            pool.enqueue(loadImage, image, false);
      pool.wait_until_empty();
      pool.wait_until_nothing_in_flight();
#if defined(__ANDROID__)
      // MEM_LOG("=== TEXTURE LOADING DONE === AvailMem: %zuMB | %zu failed preloads",
      //    getAvailableMemoryMB(), failedPreloads.size());
#endif
      #ifdef ENABLE_BGFX
      m_renderer->m_renderDevice->m_frameMutex.lock();
      #endif

      // Due to multithreaded loading and pre-allocation, check if some images could not be loaded, and perform a retry since more memory is available now
      for (auto image : failedPreloads)
         loadImage(image, true);
   }

   //----------------------------------------------------------------------------------

   m_renderer->m_renderDevice->m_mipmapsOnUpload = false;
   PLOGI << "Initializing renderer"; // For profiling
   m_progressDialog.SetProgress("Initializing Renderer..."s, 60);

   // Setup rendering and timers
   RenderState state;
   state.SetRenderState(RenderState::CULLMODE, m_ptable->m_tblMirrorEnabled ? RenderState::CULL_CW : RenderState::CULL_CCW);
   m_renderer->m_renderDevice->CopyRenderStates(false, state);
   m_renderer->m_renderDevice->SetDefaultRenderState();
   m_renderer->SetAnisoFiltering(m_ptable->m_settings.GetPlayer_ForceAnisotropicFiltering());
   m_renderer->InitLayout();
   for (RenderProbe *probe : m_ptable->m_vrenderprobe)
      probe->RenderSetup(m_renderer);
   for (auto editable : m_ptable->m_vedit)
      if (editable->GetIHitable())
         m_vhitables.push_back(editable);
   for (IEditable *hitable : m_vhitables)
   {
      hitable->GetIHitable()->TimerSetup(m_vht);
      hitable->GetIHitable()->RenderSetup(m_renderer->m_renderDevice);
      if (hitable->GetItemType() == ItemTypeEnum::eItemBall)
         m_vball.push_back(&static_cast<Ball *>(hitable)->m_hitBall);
   }

   // EM score-reel to DMD compositor (parts are now live; activates only for reel tables without a script DMD)
   m_reelDmd = std::make_unique<ReelDmd>(this);

   #if defined(EXT_CAPTURE)
   if (m_renderer->m_stereo3D == STEREO_VR)
   {
      if (m_capExtDMD)
         StartDMDCapture();
      if (m_capPUP)
         StartPUPCapture();
   }
   #endif

   if (!IsEditorMode() && m_replayPlayer == nullptr) // replay playback loads the table as scenery: no script, hence no PinMAME/FlexDMD either
   {
      PLOGI << "Starting script"; // For profiling
      m_progressDialog.SetProgress("Starting Game Scripts..."s);

      m_ptable->m_pcv->Start(); // Hook up to events and start cranking script

      // Fire Init event for table object and all 'hitable' parts, also fire Animate event of parts having it since initial setup is considered as the initial animation event
      m_ptable->FireVoidEvent(DISPID_GameEvents_Init);
      for (IEditable *const ph : m_vhitables)
      {
         if (ph->GetIHitable()->GetEventProxyBase())
         {
            ph->GetIHitable()->GetEventProxyBase()->FireVoidEvent(DISPID_GameEvents_Init);
            const ItemTypeEnum type = ph->GetItemType();
            if (type == ItemTypeEnum::eItemBumper || type == ItemTypeEnum::eItemDispReel || type == ItemTypeEnum::eItemFlipper || type == ItemTypeEnum::eItemGate
               || type == ItemTypeEnum::eItemHitTarget || type == ItemTypeEnum::eItemLight || type == ItemTypeEnum::eItemSpinner || type == ItemTypeEnum::eItemTrigger)
               ph->GetIHitable()->GetEventProxyBase()->FireVoidEvent(DISPID_AnimateEvents_Animate);
         }
      }
      m_ptable->FireOptionEvent(PinTable::OptionEventType::Initialized);
      m_ptable->FireVoidEvent(DISPID_GameEvents_Paused);
   }

   // Initialize stereo rendering
   m_renderer->UpdateStereoShaderState();

#ifdef PLAYBACK
   if (m_playback)
      m_fplaylog = fopen("c:\\badlog.txt", "r");
#endif

   const MsgPluginAPI *msgApi = &MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();

   m_onPrepareFrameMsgId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_PREPARE_FRAME);
   m_onAudioUpdatedMsgId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_AUDIO_ON_UPDATE_MSG);
   msgApi->SubscribeMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), m_onAudioUpdatedMsgId, OnAudioUpdated, this);

   m_getAuxRendererId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_AUX_RENDERER);
   m_onAuxRendererChgId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_AUX_RENDERER_CHG);
   msgApi->SubscribeMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), m_onAuxRendererChgId, OnAuxRendererChanged, this);
   OnAuxRendererChanged(m_onAuxRendererChgId, this, nullptr);

   // Signal plugins before performing static prerendering. The only thing not fully initialized is the physics (is this ok ?)
   VPXPluginAPIImpl::GetInstance().OnGameStart();

   // Open UI if requested (this also disables static prerendering, so must be done before performing it)
   if (playMode == 1)
      m_liveUI->OpenInGameUI();
   else if (playMode == 2 && m_renderer->m_stereo3D != STEREO_VR)
      m_liveUI->OpenEditorUI();

   // Pre-render all non-changing elements such as static walls, rails, backdrops, etc. and also static playfield reflections
   // This is done after starting the script and firing the Init event to allow script to adjust static parts on startup
   PLOGI << "Prerendering static parts"; // For profiling
   wintimer_init();
   m_physics->StartPhysics();
   m_renderer->RenderFrame();

#if defined(__ANDROID__) || (defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS)
   // Free compressed source data (PNG/JPEG/WebP) from all images - no longer needed after textures are on GPU
   {
      // EXCEPT images used by DispReel score reels: ReelDmd re-decodes them on the
      // CPU (via Texture::GetRawBitmap) every time the displayed score changes, to
      // composite the in-app score-reel view. EM score reels live on the backbox so
      // they are never drawn in the portrait playfield view, meaning their texture
      // may never be GPU-uploaded and their decoded buffer is not retained; if we
      // also drop the compressed source, GetRawBitmap can no longer produce pixels
      // and the reel view stays blank. Keep their source bytes (a handful of small
      // digit strips, negligible memory).
      std::set<const Texture*> keepImages;
      for (IEditable* hitable : m_vhitables)
         if (hitable->GetItemType() == ItemTypeEnum::eItemDispReel)
         {
            const Texture* tex = m_ptable->GetImage(static_cast<DispReel*>(hitable)->m_d.m_szImage);
            if (tex != nullptr)
               keepImages.insert(tex);
         }

      // A match without a photo of the table shows its playfield image instead (VersusLink::BuildPicture)
      if (g_versus != nullptr && m_ptable->GetImage(m_ptable->m_image) != nullptr)
         keepImages.insert(m_ptable->GetImage(m_ptable->m_image));

      size_t totalFreed = 0;
      for (auto image : m_ptable->m_vimage)
      {
         if (keepImages.find(image) != keepImages.end())
            continue;
         totalFreed += image->ReleaseSourceData();
      }
      // MEM_LOG("=== RELEASED COMPRESSED IMAGE DATA === Freed %zuMB | AvailMem: %zuMB",
      //    totalFreed / (1024 * 1024), getAvailableMemoryMB());
   }
#endif

   // Reset the perf counter to start time when physics starts
   wintimer_init();
   m_physics->StartPhysics();

   m_progressDialog.SetProgress("Starting..."s, 100);
   if (!IsEditorMode())
      m_ptable->FireVoidEvent(DISPID_GameEvents_UnPaused);

   PLOGI << "Startup done"; // For profiling

#ifdef __LIBVPINBALL__
   VPinballLib::VPinballLib::SendEvent(VPINBALL_EVENT_PLAYER_STARTED, nullptr);
#endif

#ifndef __STANDALONE__
   // Disable editor (Note that now that the played table use a copy, we could allow editing while playing but problem may arise with shared parts like images and mesh data)
   g_pvp->GetPropertiesDocker()->EnableWindow(FALSE);
   g_pvp->GetLayersDocker()->EnableWindow(FALSE);
   g_pvp->GetToolbarDocker()->EnableWindow(FALSE);
   if(g_pvp->GetNotesDocker()!=nullptr)
      g_pvp->GetNotesDocker()->EnableWindow(FALSE);
   if (m_ptable->m_liveBaseTable)
      m_ptable->m_liveBaseTable->EnableWindow(FALSE);
   m_progressDialog.Destroy();
   LockForegroundWindow(true);
   if (m_detectScriptHang)
      g_pvp->PostWorkToWorkerThread(HANG_SNOOP_START, NULL);
#endif

   // Broadcast a message to notify front-ends that it is 
   // time to reveal the playfield. 
#ifdef _MSC_VER
   UINT nMsgID = RegisterWindowMessage(_T("VPTableStart"));
   ::PostMessage(HWND_BROADCAST, nMsgID, NULL, NULL);
#endif

   // Show the window (for VR, even without preview, we need to create a window).
   m_playfieldWnd->Show();
   m_playfieldWnd->RaiseAndFocus();

   // Popup notification on startup
   if (m_renderer->m_stereo3D != STEREO_OFF && m_renderer->m_stereo3D != STEREO_VR && !m_renderer->m_stereo3Denabled)
      m_liveUI->PushNotification("3D Stereo is enabled but currently toggled off"s, 4000);
   const int numberOfTimesToShowTouchMessage = g_pvp->m_settings.GetPlayer_NumberOfTimesToShowTouchMessage();
   if (m_pininput.HasTouchInput() && numberOfTimesToShowTouchMessage != 0) //!! visualize with real buttons or at least the areas?? Add extra buttons?
   {
      g_pvp->m_settings.SetPlayer_NumberOfTimesToShowTouchMessage(max(numberOfTimesToShowTouchMessage - 1, 0), false);
      m_liveUI->PushNotification("You can use Touch controls on this display: bottom left area to Start Game, bottom right area to use the Plunger\n"
                                 "lower left/right for Flippers, upper left/right for Magna buttons, top left for Credits and (hold) top right to Exit"s, 12000);
   }
}

void Player::SetCloseState(CloseState state)
{
   if (m_closing != CS_CLOSED)
   {
      PLOGI << "SetCloseState called: " << (int)m_closing << " -> " << (int)state;
      m_closing = state;
   }
}

Player::~Player()
{
   assert(g_pplayer == this && g_pplayer->m_closing != CS_CLOSED);

   // Prevent ResURIResolver callbacks from firing during destruction
   // This must happen before any script events or plugin signals
   m_resURIResolver.BeginDestruction();

   // note if application exit was requested, and set the new closing state to CLOSED
   const bool appExitRequested = (m_closing == CS_CLOSE_APP);
   m_closing = CS_CLOSED;
   PLOGI << "Closing player...";

   // Signal plugins early since most fields will become invalid
   VPXPluginAPIImpl::GetInstance().OnGameEnd();

   // Stop recording before anything it references is torn down. The destructor
   // drains the write queue and finalizes the streamed session file.
   if (m_replayRecorder)
   {
      ReplayRecorder *const recorder = m_replayRecorder;
      m_replayRecorder = nullptr; // physics no longer feeds the recorder from here on
      delete recorder;
   }
   VersusLink::Destroy();
   delete m_replayGhost;
   m_replayGhost = nullptr;
   delete m_replayPlayer;
   m_replayPlayer = nullptr;

   // signal the script that the game is now exited to allow any cleanup
   if (!IsEditorMode())
   {
      m_ptable->FireVoidEvent(DISPID_GameEvents_Exit);
      if (m_detectScriptHang)
         g_pvp->PostWorkToWorkerThread(HANG_SNOOP_STOP, NULL);

      // Stop script engine before destroying objects
      m_ptable->m_pcv->CleanUpScriptEngine();

      // A PinMAME game still running now was left running by its table: its Controller was neither stopped nor released
      // (e.g. held by a backglass server). On iOS every table plays in the same process, so the next table would find
      // the previous ROM still running, with its display and sound. Have the PinMAME plugin stop it. Sent rather than
      // broadcast, so that the plugin's unsubscriptions are not deferred to the end of a broadcast.
      const MsgPluginAPI& pluginApi = MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
      const unsigned int pinmameEndpoint = pluginApi.GetPluginEndpoint("PinMAME");
      if (pinmameEndpoint != 0)
      {
         const unsigned int stopControllerMsgId = pluginApi.GetMsgID("VPINBALL", "STOP_CONTROLLER");
         pluginApi.SendMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), stopControllerMsgId, pinmameEndpoint, nullptr);
         pluginApi.ReleaseMsgID(stopControllerMsgId);
      }
   }

   // Release plugin message Ids
   const MsgPluginAPI *msgApi = &MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   msgApi->UnsubscribeMsg(m_onAudioUpdatedMsgId, OnAudioUpdated);
   msgApi->ReleaseMsgID(m_onAudioUpdatedMsgId);
   msgApi->ReleaseMsgID(m_onPrepareFrameMsgId);
   msgApi->UnsubscribeMsg(m_onAuxRendererChgId, OnAuxRendererChanged);
   msgApi->ReleaseMsgID(m_getAuxRendererId);
   msgApi->ReleaseMsgID(m_onAuxRendererChgId);

   // Save list of used textures to avoid stuttering in next play
   if ((m_ptable->m_settings.GetPlayer_CacheMode() > 0) && FileExists(m_ptable->m_filename))
   {
      try
      {
         string dir = g_pvp->GetPrefPath() + "Cache" + PATH_SEPARATOR_CHAR + m_ptable->m_title + PATH_SEPARATOR_CHAR;
         std::filesystem::create_directories(std::filesystem::path(dir));

         tinyxml2::XMLDocument xmlDoc;
         tinyxml2::XMLElement *root;
         ankerl::unordered_dense::map<string, tinyxml2::XMLElement *> textureAge;
         const string path = dir + "used_textures.xml";
         if (FileExists(path))
         {
            std::ifstream myFile(path);
            std::stringstream buffer;
            buffer << myFile.rdbuf();
            myFile.close();
            const string xml = buffer.str();
            if (xmlDoc.Parse(xml.c_str()) == tinyxml2::XML_SUCCESS)
            {
               vector<tinyxml2::XMLElement *> toRemove;
               int age;
               root = xmlDoc.FirstChildElement("textures");
               for (tinyxml2::XMLElement *node = root->FirstChildElement("texture"); node != nullptr; node = node->NextSiblingElement())
               {
                  const char *name = node->GetText();
                  if (name)
                  {
                     const string name_s = name;
                     if (textureAge.count(name_s) == 1)
                        toRemove.push_back(textureAge[name_s]);
                     textureAge[name_s] = node;
                     if (node->QueryIntAttribute("age", &age) == tinyxml2::XML_SUCCESS)
                        node->SetAttribute("age", age + 1);
                     else
                        node->SetAttribute("age", 0);
                  }
                  else
                  {
                     toRemove.push_back(node);
                  }
               }
               // Remove old entries (texture that were not used during a high number of play count)
               for (auto it = textureAge.cbegin(); it != textureAge.cend();)
               {
                  if (it->second->QueryIntAttribute("age", &age) == tinyxml2::XML_SUCCESS && age >= 100)
                  {
                     toRemove.push_back(it->second);
                     it = textureAge.erase(it);
                  }
                  else
                  {
                     ++it;
                  }
               }
               // Delete too old, duplicates and invalid nodes
               for (tinyxml2::XMLElement *node : toRemove)
                  root->DeleteChild(node);
            }
         }
         else
         {
            root = xmlDoc.NewElement("textures");
            xmlDoc.InsertEndChild(xmlDoc.NewDeclaration());
            xmlDoc.InsertEndChild(root);
         }

         vector<ITexManCacheable *> textures = m_renderer->m_renderDevice->m_texMan.GetLoadedTextures();
         for (ITexManCacheable *memtex : textures)
         {
            auto tex = std::ranges::find_if(m_ptable->m_vimage.begin(), m_ptable->m_vimage.end(), [&memtex](Texture *&x) { return (!x->m_name.empty()) && x == memtex; });
            // Loaded only: it was on the list before, or this phone loads all images one by one (FitTexturesToMemory)
            if (tex != m_ptable->m_vimage.end() && m_renderer->m_renderDevice->m_texMan.IsDrawn(memtex))
            {
               tinyxml2::XMLElement *node = textureAge[(*tex)->m_name];
               if (node == nullptr)
               {
                  node = xmlDoc.NewElement("texture");
                  node->SetText((*tex)->m_name.c_str());
                  root->InsertEndChild(node);
               }
               node->DeleteAttribute("clampu");
               node->DeleteAttribute("clampv");
               node->DeleteAttribute("filter");
               node->DeleteAttribute("prerender");
               node->SetAttribute("linear", m_renderer->m_renderDevice->m_texMan.IsLinearRGB(memtex));
               node->SetAttribute("age", 0);
            }
         }

         std::ofstream myfile(path);
         tinyxml2::XMLPrinter prn;
         xmlDoc.Print(&prn);
         myfile << prn.CStr();
         myfile.close();
      }
      catch (...)
      {
         PLOGE << "Failed to update list of texture used in table cache";
      }
   }

   // Save adjusted VR settings
   if (m_renderer->m_stereo3D == STEREO_VR)
      m_vrDevice->SaveVRSettings(g_pvp->m_settings);

   // FIXME remove or at least move legacy ushock to a plugin
   ushock_output_shutdown();

#ifdef EXT_CAPTURE
   StopCaptures();
   g_DXGIRegistry.ReleaseAll();
#endif

   delete m_liveUI;
   m_liveUI = nullptr;
   delete m_physics;
   m_physics = nullptr;

   #ifdef ENABLE_DX9
      m_renderer->m_renderDevice->m_basicShader->UnbindSamplers();
      m_renderer->m_renderDevice->m_DMDShader->UnbindSamplers();
      m_renderer->m_renderDevice->m_FBShader->UnbindSamplers();
      m_renderer->m_renderDevice->m_flasherShader->UnbindSamplers();
      m_renderer->m_renderDevice->m_lightShader->UnbindSamplers();
      m_renderer->m_renderDevice->m_ballShader->UnbindSamplers();
   #endif

   for (auto probe : m_ptable->m_vrenderprobe)
      probe->RenderRelease();
   for (auto renderable : m_vhitables)
      renderable->GetIHitable()->RenderRelease();
   for (auto hitable : m_vhitables)
      hitable->GetIHitable()->TimerRelease();
   assert(m_vballDelete.empty());
   m_vball.clear();

   if (m_implicitPlayfieldMesh && FindIndexOf(m_ptable->m_vedit, (IEditable *)m_implicitPlayfieldMesh) != -1)
   {
      RemoveFromVectorSingle(m_ptable->m_vedit, (IEditable *)m_implicitPlayfieldMesh);
      m_ptable->m_pcv->RemoveItem(m_implicitPlayfieldMesh->GetScriptable());
      m_implicitPlayfieldMesh->Release();
      m_implicitPlayfieldMesh = nullptr;
   }

   m_renderer->m_renderDevice->m_DMDShader->SetTextureNull(SHADER_tex_dmd);
   if (m_dmdFrame)
   {
      m_renderer->m_renderDevice->m_texMan.UnloadTexture(m_dmdFrame.get());
      m_dmdFrame = nullptr;
   }

#ifdef PLAYBACK
   if (m_fplaylog)
      fclose(m_fplaylog);
#endif

   for (size_t i = 0; i < m_controlclsidsafe.size(); i++)
      delete m_controlclsidsafe[i];
   m_controlclsidsafe.clear();

   m_changed_vht.clear();

#ifndef __STANDALONE__
   if (m_progressDialog.IsWindow())
      m_progressDialog.Destroy();

   // Reactivate edited table or close application if requested
   if (appExitRequested)
   {
      g_pvp->PostMessage(WM_CLOSE, 0, 0);
   }
   else
   {
      g_pvp->GetPropertiesDocker()->EnableWindow();
      g_pvp->GetLayersDocker()->EnableWindow();
      g_pvp->GetToolbarDocker()->EnableWindow();
      if (g_pvp->GetNotesDocker() != nullptr)
         g_pvp->GetNotesDocker()->EnableWindow();
      g_pvp->ToggleToolbar();
      g_pvp->ShowWindow(SW_SHOW);
      g_pvp->SetForegroundWindow();
      if (m_ptable->m_liveBaseTable)
      {
         m_ptable->m_liveBaseTable->EnableWindow();
         m_ptable->m_liveBaseTable->SetFocus();
         m_ptable->m_liveBaseTable->SetActiveWindow();
         m_ptable->m_liveBaseTable->SetDirtyDraw();
         m_ptable->m_liveBaseTable->RefreshProperties();
         m_ptable->m_liveBaseTable->BeginAutoSaveCounter();
      }
   }

   ::UnregisterClass(WIN32_PLAYER_WND_CLASSNAME, g_pvp->theInstance);
   SDL_UnregisterApp();
#endif

   // If the table is a shallow copy, then we own it and need to dispose it
   if (m_ptable->m_liveBaseTable)
      delete m_ptable;

   #ifdef ENABLE_XR
   if (m_vrDevice)
      m_vrDevice->DiscardVisibilityMask();
   #endif
   delete m_renderer;
   m_renderer = nullptr;
   LockForegroundWindow(false);
   delete m_playfieldWnd;
   m_playfieldWnd = nullptr;

   delete m_vrDevice;
   m_vrDevice = nullptr;

   m_logicProfiler.LogWorstFrame();
   if (&m_logicProfiler != m_renderProfiler)
   {
      m_renderProfiler->LogWorstFrame();
      delete m_renderProfiler;
      m_renderProfiler = nullptr;
   }
   g_frameProfiler = nullptr;

   g_pplayer = nullptr;

   restore_win_timer_resolution();

   while (ShowCursor(FALSE) >= 0);
   while (ShowCursor(TRUE) < 0);
   PLOGI << "Player closed.";

#ifdef __LIBVPINBALL__
   VPinballLib::VPinballLib::SendEvent(VPINBALL_EVENT_PLAYER_CLOSED, nullptr);
#endif
}

void Player::InitFPS()
{
   m_fps = 0.f;
   m_lastMaxChangeTime = 0;
   m_script_max = 0;
   m_physics->ResetStats();
   m_logicProfiler.Reset();
   if (&m_logicProfiler != m_renderProfiler)
      m_renderProfiler->Reset();
}

InfoMode Player::GetInfoMode() const {
   return m_infoMode;
}

ProfilingMode Player::GetProfilingMode() const
{
   const InfoMode mode = GetInfoMode();
   if (mode == IF_PROFILING)
      return ProfilingMode::PF_ENABLED;
   else
      return ProfilingMode::PF_DISABLED;
}

bool Player::ShowFPSonly() const
{
   const InfoMode mode = GetInfoMode();
   return mode == IF_FPS || mode == IF_STATIC_ONLY || mode == IF_AO_ONLY;
}

bool Player::ShowStats() const
{
   const InfoMode mode = GetInfoMode();
   return mode == IF_FPS || mode == IF_PROFILING;
}

void Player::SetPlayState(const bool isPlaying, const uint32_t delayBeforePauseMs)
{
   const bool wasPlaying = IsPlaying();
   if (isPlaying || delayBeforePauseMs == 0)
   {
      m_pauseTimeTarget = 0;
      const bool willPlay = isPlaying && m_playfieldWnd->IsFocused();
      if (wasPlaying != willPlay)
      {
         ApplyPlayingState(willPlay);
         m_playing = isPlaying;
      }
   }
   else if (wasPlaying)
      m_pauseTimeTarget = m_time_msec + delayBeforePauseMs;
}

void Player::OnFocusChanged()
{
   // A lost focus event happens during player destruction when the main window is destroyed
   if (m_closing == CS_CLOSED)
      return;
   if (m_playfieldWnd->IsFocused())
   {
      PLOGI << "Playfield window gained focus";
   }
   else
   {
      #ifdef _MSC_VER
         HWND foregroundWnd = GetForegroundWindow();
         if (foregroundWnd)
         {
            string focusedWnd = "undefined"s;
            DWORD foregroundProcessId;
            const DWORD foregroundThreadId = GetWindowThreadProcessId(foregroundWnd, &foregroundProcessId);
            char tmp[MAXSTRING];
            if (foregroundProcessId)
            {
               HANDLE foregroundProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION /* PROCESS_QUERY_INFORMATION | PROCESS_VM_READ */, FALSE, foregroundProcessId);
               if (foregroundProcess)
               {
                  if (GetProcessImageFileName(foregroundProcess, tmp, std::size(tmp)))
                     focusedWnd = tmp;
               }
            }
            GetWindowText(foregroundWnd, tmp, std::size(tmp));
            PLOGI << "Playfield window lost focus to window with title: '" << tmp << "' created by application: " << focusedWnd;
         }
         else
         {
            PLOGI << "Playfield window lost focus.";
         }

      #else
         PLOGI << "Playfield window lost focus.";
      #endif
   }
   const bool wasPlaying = IsPlaying();
   const bool willPlay = m_playing && m_playfieldWnd->IsFocused();
   if (wasPlaying != willPlay)
      ApplyPlayingState(willPlay);
}

void Player::ApplyPlayingState(const bool play)
{
   #ifndef __STANDALONE__
   if(m_debuggerDialog.IsWindow())
      m_debuggerDialog.SendMessage(RECOMPUTEBUTTONCHECK, 0, 0);
   #endif
   if (play)
   {
      m_LastKnownGoodCounter++; // Reset hang script detection
      m_noTimeCorrect = true;   // Disable physics engine time correction on next physic update
      UnpauseMusic();
      PLOGI << "Unpausing Game";
      if (!IsEditorMode())
         m_ptable->FireVoidEvent(DISPID_GameEvents_UnPaused); // signal the script that the game is now running again
   }
   else
   {
      PauseMusic();
      PLOGI << "Pausing Game";
      if (!IsEditorMode())
         m_ptable->FireVoidEvent(DISPID_GameEvents_Paused); // signal the script that the game is now paused
   }
   UpdateCursorState();
}

void Player::UpdateCursorState() const
{
   if (m_drawCursor || !IsPlaying())
   {
      while (ShowCursor(TRUE) < 0); // FIXME on a system without a mouse, it looks like this may result in an infinite loop
   }
   else
   {
      while (ShowCursor(FALSE) >= 0);
   }
}

HitBall *Player::CreateBall(const float x, const float y, const float z, const float vx, const float vy, const float vz, const float radius, const float mass)
{
   CComObject<Ball>* m_pBall;
   CComObject<Ball>::CreateInstance(&m_pBall);
   m_pBall->AddRef();
   m_pBall->Init(m_ptable, x, y, false, true);
   m_pBall->m_hitBall.m_d.m_pos.z = z + radius;
   m_pBall->m_hitBall.m_d.m_mass = mass;
   m_pBall->m_hitBall.m_d.m_radius = radius;
   m_pBall->m_hitBall.m_d.m_vel.x = vx;
   m_pBall->m_hitBall.m_d.m_vel.y = vy;
   m_pBall->m_hitBall.m_d.m_vel.z = vz;
   m_pBall->m_d.m_useTableRenderSettings = true;
   m_ptable->m_vedit.push_back(m_pBall);
   m_vhitables.push_back(m_pBall);
   m_pBall->TimerSetup(m_vht);
   m_pBall->RenderSetup(m_renderer->m_renderDevice);
   m_pBall->PhysicSetup(m_physics, false);
   if (!m_pactiveballDebug)
      m_pactiveballDebug = &m_pBall->m_hitBall;
   m_vball.push_back(&m_pBall->m_hitBall);
   if (m_replayRecorder)
      m_replayRecorder->OnBallCreated(&m_pBall->m_hitBall);
   return &m_pBall->m_hitBall;
}

void Player::DestroyBall(HitBall *pHitBall)
{
   assert(pHitBall);
   if (!pHitBall) return;

   if (m_replayRecorder)
      m_replayRecorder->OnBallDestroyed(pHitBall);
   m_playStats.OnBallDestroyed();

   RemoveFromVectorSingle(m_vball, pHitBall);
   m_vballDelete.push_back(pHitBall->m_pBall);
   pHitBall->m_pBall->PhysicRelease(m_physics, false);

   if (m_pactiveball == pHitBall)
      m_pactiveball = m_vball.empty() ? nullptr : m_vball.front();
   if (m_pactiveballDebug == pHitBall)
      m_pactiveballDebug = m_vball.empty() ? nullptr : m_vball.front();
   if (m_liveUI->m_ballControl.GetDraggedBall() == pHitBall)
      m_liveUI->m_ballControl.SetDraggedBall(nullptr);
}


void Player::FireSyncController()
{
   // Legacy implementation: timers with magic interval value have special behaviors: -2 for controller sync event
   for (HitTimer *const pht : m_vht)
      if (pht->m_interval == -2)
      {
         m_logicProfiler.EnterScriptSection(DISPID_TimerEvents_Timer, pht->m_name); 
         pht->m_pfe->FireGroupEvent(DISPID_TimerEvents_Timer);
         m_logicProfiler.ExitScriptSection(pht->m_name);
      }
}

void Player::FireTimers(const unsigned int simulationTime)
{
   HitBall *const old_pactiveball = g_pplayer->m_pactiveball;
   g_pplayer->m_pactiveball = nullptr; // No ball is the active ball for timers/key events
   for (HitTimer *const pht : m_vht)
   {
      if (pht->m_interval >= 0 && pht->m_nextfire <= simulationTime)
      {
         const unsigned int curnextfire = pht->m_nextfire;
         m_logicProfiler.EnterScriptSection(DISPID_TimerEvents_Timer, pht->m_name);
         pht->m_pfe->FireGroupEvent(DISPID_TimerEvents_Timer);
         m_logicProfiler.ExitScriptSection(pht->m_name);
         // Only add interval if the next fire time hasn't changed since the event was run. 
         // Handles corner case:
         //Timer1.Enabled = False
         //Timer1.Interval = 1000
         //Timer1.Enabled = True
         if (curnextfire == pht->m_nextfire && pht->m_interval > 0)
            while (pht->m_nextfire <= simulationTime)
               pht->m_nextfire += pht->m_interval;
      }
   }
   g_pplayer->m_pactiveball = old_pactiveball;
}

void Player::DeferTimerStateChange(HitTimer * const hittimer, bool enabled)
{
   // fakes the disabling of the timer, until it will be catched by the cleanup via m_changed_vht
   hittimer->m_nextfire = enabled ? m_time_msec + hittimer->m_interval : 0xFFFFFFFF;
   // to avoid problems with timers dis/enabling themselves, store all the changes in a list
   for (auto& changed_ht : m_changed_vht)
      if (changed_ht.m_timer == hittimer)
      {
         changed_ht.m_enabled = enabled;
         return;
      }
   TimerOnOff too;
   too.m_enabled = enabled;
   too.m_timer = hittimer;
   m_changed_vht.push_back(too);
}

void Player::ApplyDeferredTimerChanges()
{
   // do the en/disable changes for the timers that piled up
   for (size_t i = 0; i < m_changed_vht.size(); ++i)
      if (m_changed_vht[i].m_enabled) // add the timer?
      {
         if (FindIndexOf(m_vht, m_changed_vht[i].m_timer) < 0)
            m_vht.push_back(m_changed_vht[i].m_timer);
      }
      else // delete the timer?
      {
         const int idx = FindIndexOf(m_vht, m_changed_vht[i].m_timer);
         if (idx >= 0)
            m_vht.erase(m_vht.begin() + idx);
      }
   m_changed_vht.clear();
}


string Player::GetPerfInfo()
{
   // Make it more or less readable by updating only once per second
   static string txt;
   static uint32_t lastUpdate = 0;
   const uint32_t now = msec();
   if (lastUpdate != 0 && now - lastUpdate < 1000)
      return txt;

   lastUpdate = now;
   std::ostringstream info;
   info << std::fixed << std::setprecision(1);
   
   const bool resetMax = m_time_msec - m_lastMaxChangeTime > 1000;

   if (m_logicProfiler.GetPrev(FrameProfiler::PROFILE_SCRIPT) > m_script_max || resetMax)
      m_script_max = m_logicProfiler.GetPrev(FrameProfiler::PROFILE_SCRIPT);

   if (resetMax)
      m_lastMaxChangeTime = m_time_msec;

   // Renderer additional information
   info << "Triangles: " << ((m_renderer->m_renderDevice->m_frameDrawnTriangles + 999) / 1000) << "k per frame, "
        << ((m_renderer->GetNPrerenderTris() + m_renderer->m_renderDevice->m_frameDrawnTriangles + 999) / 1000) << "k overall.\n";
   info << "Draw calls: " << m_renderer->m_renderDevice->Perf_GetNumDrawCalls() << "  (" << m_renderer->m_renderDevice->Perf_GetNumLockCalls() << " Locks)\n";
   info << "State changes: " << m_renderer->m_renderDevice->Perf_GetNumStateChanges() << '\n';
   info << "Texture changes: " << m_renderer->m_renderDevice->Perf_GetNumTextureChanges() << " (" << m_renderer->m_renderDevice->Perf_GetNumTextureUploads() << " Uploads)\n";
   info << "Shader/Parameter changes: " << m_renderer->m_renderDevice->Perf_GetNumTechniqueChanges() << " / " << m_renderer->m_renderDevice->Perf_GetNumParameterChanges() << '\n';
   info << "Objects: " << static_cast<unsigned int>(m_vhitables.size()) << '\n';
   info << '\n';

   // Physics additional information
   info << m_physics->GetPerfInfo(resetMax);
   info << "Ball Velocity / Ang.Vel.: " << (m_pactiveball ? (m_pactiveball->m_d.m_vel + (float)PHYS_FACTOR * m_physics->GetGravity()).Length() : -1.f) << ' '
        << (m_pactiveball ? (m_pactiveball->m_angularmomentum / m_pactiveball->Inertia()).Length() : -1.f) << '\n';

   info << "Flipper keypress to rotate: "
      << ((int64_t)(m_pininput.m_leftkey_down_usec_rotate_to_end - m_pininput.m_leftkey_down_usec) < 0 ? int_as_float(0x7FC00000) : (double)(m_pininput.m_leftkey_down_usec_rotate_to_end - m_pininput.m_leftkey_down_usec) / 1000.) << " ms ("
      << ((int)(m_pininput.m_leftkey_down_frame_rotate_to_end - m_pininput.m_leftkey_down_frame) < 0 ? -1 : (int)(m_pininput.m_leftkey_down_frame_rotate_to_end - m_pininput.m_leftkey_down_frame)) << " f) to eos: "
      << ((int64_t)(m_pininput.m_leftkey_down_usec_EOS - m_pininput.m_leftkey_down_usec) < 0 ? int_as_float(0x7FC00000) : (double)(m_pininput.m_leftkey_down_usec_EOS - m_pininput.m_leftkey_down_usec) / 1000.) << " ms ("
      << ((int)(m_pininput.m_leftkey_down_frame_EOS - m_pininput.m_leftkey_down_frame) < 0 ? -1 : (int)(m_pininput.m_leftkey_down_frame_EOS - m_pininput.m_leftkey_down_frame)) << " f)\n";

   // Draw performance readout - at end of CPU frame, so hopefully the previous frame
   //  (whose data we're getting) will have finished on the GPU by now.
   #if defined(ENABLE_DX9) // No GPU profiler for OpenGL / BGFX
   if (GetProfilingMode() != PF_DISABLED && m_closing == CS_PLAYING)
   {
      info << '\n';
      info << "Detailed (approximate) GPU profiling:\n";

      m_renderer->m_gpu_profiler.WaitForDataAndUpdate();

      double dTDrawTotal = 0.0;
      for (GTS gts = GTS_BeginFrame; gts < GTS_EndFrame; gts = GTS(gts + 1))
         dTDrawTotal += m_renderer->m_gpu_profiler.DtAvg(gts);

      info << std::setw(4) << std::setprecision(2);
      if (GetProfilingMode() == PF_ENABLED)
      {
         info << " Draw time: " << float(1000.0 * dTDrawTotal) << " ms\n";
         for (GTS gts = GTS(GTS_BeginFrame + 1); gts < GTS_EndFrame; gts = GTS(gts + 1))
         {
            info << "   " << GTS_name[gts] << ": " << float(1000.0 * m_renderer->m_gpu_profiler.DtAvg(gts)) << " ms (" << float(100. * m_renderer->m_gpu_profiler.DtAvg(gts) / dTDrawTotal) << "%%)\n";
         }
         info << " Frame time: " << float(1000.0 * (dTDrawTotal + m_renderer->m_gpu_profiler.DtAvg(GTS_EndFrame))) << " ms\n";
      }
      else
      {
         for (GTS gts = GTS(GTS_BeginFrame + 1); gts < GTS_EndFrame; gts = GTS(gts + 1))
         {
            info << ' ' << GTS_name_item[gts] << ": " << float(1000.0 * m_renderer->m_gpu_profiler.DtAvg(gts)) << " ms (" << float(100. * m_renderer->m_gpu_profiler.DtAvg(gts) / dTDrawTotal)
                 << "%%)\n";
         }
      }
   }
   #endif

   txt = info.str();

   return txt;
}

void Player::LockForegroundWindow(const bool enable)
{
#ifdef _MSC_VER
   // TODO how do we handle this situation with multiple windows, some being full-screen, other not ?
   if (m_playfieldWnd->IsFullScreen()) // revert special tweaks of exclusive full-screen app
      ::LockSetForegroundWindow(enable ? LSFW_LOCK : LSFW_UNLOCK);
#endif
}

//+++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++

void Player::ProcessOSMessages()
{
   const uint64_t startTick = usec();
   SDL_Event e;
   bool isPFWnd = true;
   static Vertex2D dragStart;
   static int dragging = 0;
#ifndef __LIBVPINBALL__
   while (SDL_PollEvent(&e) != 0)
#else
   while (VPinballLib::VPinballLib::Instance().PollAppEvent(e))
#endif
   {
      switch (e.type)
      {
      case SDL_EVENT_QUIT: SetCloseState(Player::CloseState::CS_STOP_PLAY); break;
      case SDL_EVENT_WINDOW_FOCUS_GAINED:
      case SDL_EVENT_WINDOW_FOCUS_LOST:
         isPFWnd = SDL_GetWindowFromID(e.window.windowID) == m_playfieldWnd->GetCore();
         OnFocusChanged();
         break;

      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
         
         isPFWnd = SDL_GetWindowFromID(e.window.windowID) == m_playfieldWnd->GetCore();
         SetCloseState(Player::CloseState::CS_STOP_PLAY);
         break;

      case SDL_EVENT_KEY_UP:
      case SDL_EVENT_KEY_DOWN:
         isPFWnd = SDL_GetWindowFromID(e.key.windowID) == m_playfieldWnd->GetCore();
         ShowMouseCursor(false);
         break;

      case SDL_EVENT_TEXT_INPUT: isPFWnd = SDL_GetWindowFromID(e.text.windowID) == m_playfieldWnd->GetCore(); break;
      case SDL_EVENT_MOUSE_WHEEL: isPFWnd = SDL_GetWindowFromID(e.wheel.windowID) == m_playfieldWnd->GetCore(); break;
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_UP:
         isPFWnd = SDL_GetWindowFromID(e.button.windowID) == m_playfieldWnd->GetCore();
         if (!isPFWnd)
         {
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP)
               dragging = 0;
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && dragging == 0)
               dragging = 1;
         }
         break;

      case SDL_EVENT_MOUSE_MOTION:
         isPFWnd = SDL_GetWindowFromID(e.motion.windowID) == m_playfieldWnd->GetCore();
         if (isPFWnd)
         {
            static float m_lastcursorx = FLT_MAX, m_lastcursory = FLT_MAX;
            if (m_lastcursorx != e.motion.x || m_lastcursory != e.motion.y)
            {
               m_lastcursorx = e.motion.x;
               m_lastcursory = e.motion.y;
               ShowMouseCursor(true);
            }
         }
         else if (dragging)
         {
            // Handle dragging of auxiliary windows
            static const std::vector<string> settingPages = {
               "settings/display_backglass"s,
               "settings/display_scoreview"s,
               "settings/display_topper"s,
            };
            const SDL_Window *const sdlWnd = SDL_GetWindowFromID(e.motion.windowID);
            std::vector<VPX::Window *> windows = {
               m_backglassOutput.GetWindow(),
               m_scoreViewOutput.GetWindow(),
               m_topperOutput.GetWindow(),
            };
            for (int i = 0; i <3; i++)
            {
               VPX::Window *wnd = windows[i];
               if (wnd && (sdlWnd == wnd->GetCore()) && m_liveUI->m_inGameUI.IsOpened(settingPages[i]))
               {
                  SDL_Point point;
                  wnd->GetPos(point.x, point.y);
                  SDL_DisplayID display = SDL_GetDisplayForPoint(&point);
                  Vertex2D click((float)point.x + e.motion.x, (float)point.y + e.motion.y);
                  point.x = static_cast<int>(static_cast<float>(point.x) + click.x - dragStart.x);
                  point.y = static_cast<int>(static_cast<float>(point.y) + click.y - dragStart.y);
                  if (display)
                  {
                     SDL_Rect bounds;
                     SDL_GetDisplayBounds(display, &bounds);
                     point.x = clamp(point.x, bounds.x, bounds.x + bounds.w - wnd->GetWidth());
                     point.y = clamp(point.y, bounds.y, bounds.y + bounds.h - wnd->GetHeight());
                  }
                  if (dragging > 1)
                     wnd->SetPos(point.x, point.y);
                  dragStart = click;
                  dragging = 2;
                  break;
               }
            }
         }
         break;
      }

      if (isPFWnd)
      {
         // Forward events to ImGui, including touch/pen events which are forwarded as mouse events
         const int orientation = m_liveUI->GetUIOrientation();
         auto applyPFRotation = [orientation](const float x, const float y, float& rx, float& ry)
         {
            switch (orientation)
            {
            case 0:
               rx = x;
               ry = y;
               break;
            case 1:
               rx = y;
               ry = ImGui::GetIO().DisplaySize.y - x;
               break;
            case 2:
               rx = x;
               ry = ImGui::GetIO().DisplaySize.y - y;
               break;
            case 3:
               rx = ImGui::GetIO().DisplaySize.x - y;
               ry = x;
               break;
            default: assert(false); return;
            }
         };
         if (e.type == SDL_EVENT_MOUSE_MOTION)
         {
            SDL_Event rotatedEvent = e;
            applyPFRotation(e.motion.x, e.motion.y, rotatedEvent.motion.x, rotatedEvent.motion.y);
            ImGui_ImplSDL3_ProcessEvent(&rotatedEvent);
         }
         else
            ImGui_ImplSDL3_ProcessEvent(&e);
      }

      m_pininput.HandleSDLEvent(e);

      // Limit to 1ms of OS message processing per call
      if ((usec() - startTick) > 1000ull)
         break;
   }
};

// iOS keeps apps off the fast CPU cores of a warm iPhone, and a game whose machine's CPU is interpreted (iOS has no JIT)
// can then run slow, its sound with it. An iPhone 16e still keeps up at Fair (1), so only Serious (3) or a
// game that falls behind counts. Half the frames leave the game the time it needs. Once on, the limit stays
// until the table closes: going back would heat the device again, and the frame rate would go up and down
void Player::UpdateHeatFrameLimit()
{
#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
   if (m_heatFrameLimit.load(std::memory_order_relaxed) > 0.f || (RuntimeStats::GetThermalStatus() < 3 && !m_gameSlow))
      return;
   const uint64_t now = usec();
   if (now - m_lastHeatCheckUs < 1000000ull)
      return;
   m_lastHeatCheckUs = now;
   int interpreted = 0; // answered by the plugin that runs the table's game
   const MsgPluginAPI* const msgApi = &MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   const unsigned int msgId = msgApi->GetMsgID("VPINBALL", "GET_CPU_INTERPRETED");
   msgApi->BroadcastMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), msgId, &interpreted);
   msgApi->ReleaseMsgID(msgId);
   if (!interpreted)
      return;
   m_heatFrameLimit.store(30.f, std::memory_order_relaxed);
   PLOGI << (m_gameSlow ? "The game falls behind" : "The device is hot") << " (thermal " << RuntimeStats::GetThermalStatus() << "): 30 FPS until the table closes";
#endif
}

// iOS can take the fast cores away without reporting any heat, so the game's own speed counts too: a machine that runs
// at full speed makes a second of sound each second
void Player::WatchGameSpeed(double soundSeconds)
{
#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
   const uint64_t now = usec();
   if (m_speedStartUs == 0)
      m_speedStartUs = now;
   // Not while the machine starts (always slower), nor across a pause
   if (now - m_speedStartUs < 15000000ull || now - m_speedLastUs > 300000ull)
   {
      m_speedWindowUs = now;
      m_speedSound = 0.;
      m_slowWindows = 0;
   }
   else
   {
      m_speedSound += soundSeconds;
      const double wall = static_cast<double>(now - m_speedWindowUs) * 1e-6;
      if (wall >= 1.)
      {
         m_slowWindows = m_speedSound < 0.95 * wall ? m_slowWindows + 1 : 0;
         m_gameSlow |= m_slowWindows >= 2;
         m_speedWindowUs = now;
         m_speedSound = 0.;
      }
   }
   m_speedLastUs = now;
#endif
}

void Player::UpdateGameLogic()
{
   UpdateHeatFrameLimit();
   #ifdef MSVC_CONCURRENCY_VIEWER
   //series.write_flag(_T("Sync"));
   span *tagSpan = new span(series, 1, _T("Sync"));
   #endif

   ProcessOSMessages();

   if (!IsEditorMode())
   {
      m_pininput.ProcessInput(); // Trigger key events to sync with controller
      if (m_replayPlayer)
         m_replayPlayer->Update(); // Replay playback: drive recorded state instead of simulating
      else
      {
         m_physics->UpdatePhysics(); // Update physics (also triggering events, syncing with controller)
         // TODO These updates should also be done directly in the physics engine after collision events
         FireSyncController(); // Trigger script sync event (to sync solenoids back)

         // Composite EM score reels into the default DMD frame so the ScoreView shows them.
         if (m_reelDmd && m_reelDmd->ShouldActivate())
            m_reelDmd->Update();

         if (m_replayRecorder)
            m_replayRecorder->OnFrame(); // diff-record script-driven visual state at frame cadence
      }
   }

   MsgPI::MsgPluginManager::GetInstance().ProcessAsyncCallbacks();

   #ifdef MSVC_CONCURRENCY_VIEWER
   delete tagSpan;
   #endif
}

void Player::GameLoop()
{
   // Stereo must be run unthrottled to let OpenVR set the frame pace according to the head set
   assert(!(m_renderer->m_stereo3D == STEREO_VR && (m_videoSyncMode != VideoSyncMode::VSM_NONE || m_maxFramerate < 1000.f)));

   #ifdef ENABLE_BGFX
      // The constructor's Renderer::RenderFrame() ("Prerendering static parts") built a full frame
      // that is never submitted: the flush post below finds m_framePending false, so the render
      // thread skips it and its content merges into the first game-loop frame. Its begin-of-frame
      // commands are Ball::Render position late-updates capturing Ball* by pointer; if a ball is
      // destroyed before the first frame (e.g. a trough fill ball draining on the first physics
      // step), FinishFrame frees it before the render thread executes the stale lambda ->
      // SIGSEGV on a null RenderDevice* (si_addr 0x1e8). Drop them here, still under m_frameMutex
      // so the render thread cannot be executing. End-of-frame commands are kept on purpose: the
      // reflection probe prerender defers 'delete accumulationSurface' and must still run.
      m_renderer->m_renderDevice->ClearBeginOfFrameCmds();

      // Flush any pending frame
      m_renderer->m_renderDevice->m_frameReadySem.post();

      m_renderer->m_renderDevice->m_frameMutex.unlock();
      m_logicProfiler.SetThreadLock();

      #ifdef __LIBVPINBALL__
         auto gameLoop = [this]() {
            MultithreadedGameLoop();
         };
         VPinballLib::VPinballLib::Instance().SetGameLoop(gameLoop);
      #else
         MultithreadedGameLoop();
      #endif
   #else
      delete m_renderProfiler;
      m_renderProfiler = &m_logicProfiler;
      if (m_videoSyncMode == VideoSyncMode::VSM_FRAME_PACING)
         FramePacingGameLoop();
      else
         GPUQueueStuffingGameLoop();
   #endif
}

void Player::MultithreadedGameLoop()
{
#ifdef ENABLE_BGFX
   while (GetCloseState() == CS_PLAYING || GetCloseState() == CS_USER_INPUT
#ifdef __LIBVPINBALL__
      || GetCloseState() == CS_CLOSE_CAPTURE_SCREENSHOT
#endif
   )
   {
      // Continuously process input, synchronize with emulation and step physics to keep latency low
      UpdateGameLogic();

      // If rendering thread is ready, push a new frame as soon as possible
      if (!m_renderer->m_renderDevice->m_framePending && m_renderer->m_renderDevice->m_frameMutex.try_lock())
      {
#ifdef __ANDROID__
         // Enforce m_maxFramerate in the BGFX path. The existing active-throttle at player.cpp:1719
         // only runs in the DX9 GPUQueueStuffingGameLoop. Throttle BEFORE PrepareFrame so the
         // cadence is measured between consecutive PrepareFrame starts — doing it after causes the
         // next iteration's UpdateGameLogic to add ~3ms per cycle, dragging 60fps down to ~53.
         if (m_lastPrepareStartUs != 0 && m_maxFramerate > 0.f && m_maxFramerate < 1000.f)
         {
            const uint64_t now = usec();
            const uint64_t target = m_lastPrepareStartUs + static_cast<uint64_t>(1000000.0 / (double)m_maxFramerate);
            if (now < target)
            {
               m_logicProfiler.EnterProfileSection(FrameProfiler::PROFILE_SLEEP);
               uOverSleep((target - now) * 1000ull); // uOverSleep takes ns
               m_logicProfiler.ExitProfileSection();
            }
         }
         m_lastPrepareStartUs = usec();
#endif
         FinishFrame();
         if (m_resizedPixelWidth > 0 && m_resizedPixelHeight > 0)
         {
            // A pixel or two is a rounding of the size in window units, not a new size
            if (abs(m_resizedPixelWidth - m_playfieldWnd->GetPixelWidth()) > 2 || abs(m_resizedPixelHeight - m_playfieldWnd->GetPixelHeight()) > 2)
            {
               m_playfieldWnd->OnResized(m_resizedWidth, m_resizedHeight, m_resizedPixelWidth, m_resizedPixelHeight);
               m_renderer->OnWindowResized();
            }
            m_resizedPixelWidth = m_resizedPixelHeight = 0;
         }
         m_lastFrameSyncOnFPS = (m_videoSyncMode != VideoSyncMode::VSM_NONE) && ((m_logicProfiler.GetSlidingAvg(FrameProfiler::PROFILE_FRAME) - 100) * m_playfieldWnd->GetRefreshRate() < 1000000);
         PrepareFrame();
         m_renderer->m_renderDevice->m_framePending = true;
         m_renderer->m_renderDevice->m_frameReadySem.post();
         m_renderer->m_renderDevice->m_frameMutex.unlock();
      }
#ifndef __LIBVPINBALL__
      else
      {
         m_logicProfiler.EnterProfileSection(FrameProfiler::PROFILE_SLEEP);
         // Sadly waiting is very imprecise (at least on Windows) and we suffer a bit from it.
         // On Windows 10/11 experiments show a minimum delay around 300-500us (half a ms) leading to an overall latency around 2ms
         uOverSleep(100000);
         // The other option would be to use spin wait to achieve sub ms overall latency but this is too CPU intensive:
         // YieldProcessor();
         m_logicProfiler.ExitProfileSection();
      }
#else
      else
      {
         // Render thread is busy - yield CPU to prevent starving it.
         // Without this, the game logic thread spin-waits at 40kHz+ burning a full core,
         // which causes frame drops and sluggish visual feedback on faster devices.
         // Instrument the sleep so the PerfUI Sleep row reflects real wait time on Android, matching the Windows branch above.
         m_logicProfiler.EnterProfileSection(FrameProfiler::PROFILE_SLEEP);
         uOverSleep(100000); // ~100us target, gives render thread CPU time
         m_logicProfiler.ExitProfileSection();
      }
      // Android and iOS use SDL main callbacks and use SDL_AppIterate
      break;
#endif
   }
#endif
}

void Player::GPUQueueStuffingGameLoop()
{
   // Legacy main loop performs the frame as a single block. This leads to having the input <-> physics stall between frames increasing
   // the latency and causing syncing problems with PinMAME (which runs in real-time and expects real-time inputs, especially for video modes
   // with repeated button presses like Black Rose's "Walk the Plank Video Mode" or Lethal Weapon 3's "Battle Video Mode")
   // This also leads to filling up the GPU render queue leading to a few frame latency, depending on driver setup
   while (GetCloseState() == CS_PLAYING || GetCloseState() == CS_USER_INPUT)
   {
      #ifdef MSVC_CONCURRENCY_VIEWER
      series.write_flag(_T("Frame"));
      #endif

      UpdateGameLogic();

      PrepareFrame();

      UpdateGameLogic();

      SubmitFrame();

      UpdateGameLogic();

      // Present & VSync
      #ifdef MSVC_CONCURRENCY_VIEWER
      span* tagSpan = new span(series, 1, _T("Flip"));
      #endif
      m_renderProfiler->EnterProfileSection(FrameProfiler::PROFILE_RENDER_FLIP);
      m_renderer->m_renderDevice->Flip();
      #if defined(ENABLE_DX9) // DirectX 9 does not support native adaptive sync, so we must emulate it at the application level
      if (m_videoSyncMode == VideoSyncMode::VSM_ADAPTIVE_VSYNC && m_fps > m_maxFramerate * ADAPT_VSYNC_FACTOR)
         m_renderer->m_renderDevice->WaitForVSync(false);
      #endif
      m_renderProfiler->ExitProfileSection();

      FinishFrame();

      // Adjust framerate if requested by user (i.e. not using a synchronization mode that will lead to blocking calls aligned to the display refresh rate)
      if (m_videoSyncMode == VideoSyncMode::VSM_NONE || m_maxFramerate < m_playfieldWnd->GetRefreshRate()) // The synchronization is not already performed by VSYNC
      {
         const int timeForFrame = static_cast<int>(usec() - m_startFrameTick);
         const int targetTime = static_cast<int>(1000000. / (double)m_maxFramerate);
         if (timeForFrame < targetTime)
         {
            m_renderProfiler->EnterProfileSection(FrameProfiler::PROFILE_RENDER_SLEEP);
            uSleep(targetTime - timeForFrame);
            m_renderProfiler->ExitProfileSection();
         }
      }

      #ifdef MSVC_CONCURRENCY_VIEWER
      delete tagSpan;
      #endif
   }
}

void Player::FramePacingGameLoop()
{
   // The main loop tries to perform a constant input/physics cycle at a 1ms pace while feeding the GPU command queue at a stable rate, without multithreading.
   // These 2 tasks are designed as follows:
   // - Input/Physics: acquire, then process input (executing script events that will trigger the PinMAME controller), then allow
   //   physics to catch up to the real machine time. The aim is to run at real time speed since the PinMAME controller does so and requires
   //   its input to be done the same way, and some flipper tricks depend a lot on precise timings.
   // - Rendering: it is performed in 3 steps:
   //   . Collect (C): update table (animation, per frame timers), build a render (R) command sequence (ideally without any GPU interaction, not yet implemented as such)
   //   . Submit  (S): Feed all commands to the GPU command queue
   //   . Finish  (F): Schedule frame presentation at the right time, perform per frame tasks
   //
   // The overall sequence looks like this (input/physics is not shown and is done as frequently as possible on the CPU, frames alternate upper/lower case):
   // Display ......v.......V.......v.......V......
   // CPU     CSS....Fcss....fCSS....Fcss....fCSS..
   // GPU     .RRRRRRR.rrrrrrr.RRRRRRR.rrrrrrr.RRRR
   // It shows that we aim at always having one frame prepared before the next VBlank. This implies a 1 frame latency but allows
   // to keep the GPU mostly always busy with lower stutter risk (missing a frame, not rendering a point in time at the right time).
   //
   // If the system is high end and the table not too demanding, it may look like this:
   // Display ......v.......V.......v.......V......
   // CPU     CS.....Fcs.....fCS.....Fcs.....fCS...
   // GPU     .RRR.....rrr.....RRR.....rrr.....RRR.
   // In these situations, to lower input-render latency, we could delay the frame start instead of starting directly after submitting 
   // the previous frame. This is not implemented for the time being.
   //
   // On the opposite, if the table is too demanding, the VBlank will be ignored and the rendering would try to catch up:
   // Display ......V...X...V....x..V.....X.V.....xV.......VX.....Vx......V.X....
   // CPU     CCSSS..Fccssss.fCCSSSSSFccssssssFCCSSSSSFccssssssFCCSSSSSFccssssssf
   // GPU     ..RRRRRRRRRrrrrrrrrrRRRRRRRRRrrrrrrrrRRRRRRRRRrrrrrrrrRRRRRRRRRrrrr
   // It shows that after the first few frames, the CPU will hit a blocking call when submitting to the GPU render queue (longer submit phase).
   // This would defeat the design since during the blocking call, the CPU is stalled and VPX's input/physics will lag behind PinMAME.
   // It also shows that since frames arrive late, they are pushed to the display out of sync. Whether they will wait for the next VBlank or 
   // not (causing tearing) depends on the user setup (DWM, fullscreen,...).
   //
   // What we do is adjust the target frame length based on averaged previous frame length (sliding average searching to get back to 
   // refresh rate). On the following diagram, it is shown as some 'W' for additional wait during which input/physics is still processed.
   // Display ......V...X...V.....x.V.......VX.....V..x....V....X.V.......Vx.....
   // CPU     CCSSS..WWFccsss..wwfCCSSS..WWFccsss..wwfCCSSS..WWFccsss..wwfCCSSSS.
   // GPU     ..RRRRRRRRR.rrrrrrrrr.RRRRRRRRR.rrrrrrrrr.RRRRRRRRR.rrrrrrrrr.RRRRR
   // This also allows, if selected (not shown), to only use multiples of the refresh rate to enforce that frames are in sync with VBlank.
   constexpr bool debugLog = false;

   while (GetCloseState() == CS_PLAYING || GetCloseState() == CS_USER_INPUT)
   {
      #ifdef MSVC_CONCURRENCY_VIEWER
      series.write_flag(_T("Frame"));
      #endif

      UpdateGameLogic();

      PLOGI_IF(debugLog) << "Frame Collect [Last frame length: " << ((double)m_logicProfiler.GetPrev(FrameProfiler::PROFILE_FRAME) / 1000.0) << "ms] at " << usec();
      PrepareFrame();

      UpdateGameLogic();

      PLOGI_IF(debugLog) << "Frame Submit at " << usec();
      SubmitFrame();
      m_renderProfiler->EnterProfileSection(FrameProfiler::PROFILE_RENDER_SLEEP);

      // Wait for at least one VBlank after last frame submission (adaptive sync)
      while (m_renderer->m_renderDevice->m_vsyncCount == 0)
      {
         m_curFrameSyncOnVBlank = true;
         YieldProcessor();
         UpdateGameLogic();
      }

      // If the user asked to sync on a lower frame rate than the refresh rate, then wait for it
      if (m_maxFramerate != m_playfieldWnd->GetRefreshRate())
      {
         const uint64_t now = usec();
         const unsigned int refreshLength = static_cast<unsigned int>(1000000. / (double)m_playfieldWnd->GetRefreshRate());
         const unsigned int minimumFrameLength = static_cast<unsigned int>(1000000. / (double)m_maxFramerate);
         const unsigned int maximumFrameLength = 5 * refreshLength;
         const unsigned int targetFrameLength = clamp(refreshLength - 2000, min(minimumFrameLength, maximumFrameLength), maximumFrameLength);
         while (now - m_renderer->m_renderDevice->m_lastPresentFrameTick < targetFrameLength)
         {
            m_curFrameSyncOnFPS = true;
            YieldProcessor();
            UpdateGameLogic();
         }
      }

      // Schedule frame presentation, ask for an asynchronous VBlank, start preparing next frame
      #ifdef MSVC_CONCURRENCY_VIEWER
      span* tagSpan = new span(series, 1, _T("Flip"));
      #endif
      m_lastFrameSyncOnVBlank = m_curFrameSyncOnVBlank;
      m_lastFrameSyncOnFPS = m_curFrameSyncOnFPS;
      PLOGI_IF(debugLog) << "Frame Scheduled at " << usec() << ", Waited for VBlank: " << m_curFrameSyncOnVBlank << ", Waited for FPS: " << m_curFrameSyncOnFPS;
      m_renderer->m_renderDevice->m_vsyncCount = 0;
      m_renderProfiler->ExitProfileSection(); // Out of Sleep section
      m_renderProfiler->EnterProfileSection(FrameProfiler::PROFILE_RENDER_FLIP);
      m_renderer->m_renderDevice->Flip();
      m_renderer->m_renderDevice->WaitForVSync(true);
      m_renderProfiler->ExitProfileSection();
      FinishFrame();
      m_curFrameSyncOnVBlank = m_curFrameSyncOnFPS = false;
      #ifdef MSVC_CONCURRENCY_VIEWER
      delete tagSpan;
      #endif
   }
}

extern void PrecompSplineTonemap(const float displayMaxLum, float out[6]);

#ifdef ENABLE_BGFX
void Player::OnWindowResized(const int w, const int h, const int pixelW, const int pixelH)
{
   m_resizedWidth = w;
   m_resizedHeight = h;
   m_resizedPixelWidth = pixelW;
   m_resizedPixelHeight = pixelH;
}
#endif

void Player::PrepareFrame()
{
   // Rendering outputs to m_renderDevice->GetBackBufferTexture(). If MSAA is used, it is resolved as part of the rendering (i.e. this surface is NOT the MSAA render surface but its resolved copy)
   // Then it is tonemapped/bloom/dither/... to m_renderDevice->GetPostProcessRenderTarget1() if needed for postprocessing (sharpen, FXAA,...), or directly to the main output framebuffer otherwise
   // The optional postprocessing is done from m_renderDevice->GetPostProcessRenderTarget1() to the main output framebuffer
   #ifdef MSVC_CONCURRENCY_VIEWER
   span* tagSpan = new span(series, 1, _T("Prepare"));
   #endif

   m_logicProfiler.NewFrame(m_time_msec);
   m_logicProfiler.EnterProfileSection(FrameProfiler::PROFILE_PREPARE_FRAME);

   m_overall_frames++; // This causes the next VPinMame <-> VPX sync to update light status which can be heavy since it needs to perform PWM integration of all lights
   if (m_replayPlayer)
      m_replayPlayer->OnFramePrepared(m_overall_frames); // replay export: is this frame one of the video's
   m_LastKnownGoodCounter++;
   m_startFrameTick = usec();
   
   VPXPluginAPIImpl::GetInstance().BroadcastVPXMsg(m_onPrepareFrameMsgId, nullptr);
   
   #ifdef EXT_CAPTURE
   // Trigger captures
   if (m_renderer->m_stereo3D == STEREO_VR)
      UpdateExtCaptures();
   #endif

   // Update visually animated parts (e.g. primitives, reels, gates, lights, bumper-skirts, hittargets, etc)
   if (IsPlaying())
   {
      const float diff_time_msec = (float)(m_time_msec - m_last_frame_time_msec);
      m_last_frame_time_msec = m_time_msec;
      if (diff_time_msec > 0.f)
         for (size_t i = 0; i < m_ptable->m_vedit.size(); ++i)
         {
            Hitable *const ph = m_ptable->m_vedit[i]->GetIHitable();
            if (ph)
               ph->UpdateAnimation(diff_time_msec);
         }
   }

   // New Frame event: Legacy implementation with timers with magic interval value have special behaviors, here -1 for onNewFrame event
   for (HitTimer *const pht : m_vht)
      if (pht->m_interval == -1) {
         m_logicProfiler.EnterScriptSection(DISPID_TimerEvents_Timer, pht->m_name); 
         pht->m_pfe->FireGroupEvent(DISPID_TimerEvents_Timer);
         m_logicProfiler.ExitScriptSection(pht->m_name);
      }

   // Check if we should turn animate the plunger light.
   ushock_output_set(HID_OUTPUT_PLUNGER, ((m_time_msec - m_LastPlungerHit) < 512) && ((m_time_msec & 512) > 0));

   // Shake screen when nudging
   if (m_NudgeShake > 0.0f)
   {
      Vertex2D offset = m_physics->GetScreenNudge();
      m_renderer->SetScreenOffset(m_NudgeShake * offset.x, m_NudgeShake * offset.y);
   }
   else
      m_renderer->SetScreenOffset(0.f, 0.f);

   #if defined(ENABLE_DX9)
   // Kill the profiler so that it does not affect performance
   if (m_infoMode != IF_PROFILING)
      m_renderer->m_gpu_profiler.Shutdown();
   if (GetProfilingMode() == PF_ENABLED)
      m_renderer->m_gpu_profiler.BeginFrame(m_renderer->m_renderDevice->GetCoreDevice());
   #endif
   
   #if defined(ENABLE_BGFX)
   // Since the script can be somewhat lengthy, we do an additional sync here
   UpdateGameLogic();
   #endif

   #ifdef MSVC_CONCURRENCY_VIEWER
   delete tagSpan;
   #endif

   #ifdef MSVC_CONCURRENCY_VIEWER
   tagSpan = new span(series, 1, _T("Build.RF"));
   #endif

   // Prepare main 3D scene frame, then apply screenspace transforms, including ancillary window rendering (MSAA, AO, AA, stereo, ball motion blur, tonemapping, dithering, bloom,...)
   m_renderer->RenderFrame();

   m_physics->ResetPerFrameStats();

   m_logicProfiler.ExitProfileSection();

   #ifdef MSVC_CONCURRENCY_VIEWER
   delete tagSpan;
   #endif
}

void Player::SubmitFrame()
{
   #ifdef MSVC_CONCURRENCY_VIEWER
   span* tagSpan = new span(series, 1, _T("Submit"));
   #endif
   m_renderProfiler->EnterProfileSection(FrameProfiler::PROFILE_RENDER_SUBMIT);
   m_renderer->m_renderDevice->SubmitRenderFrame();
   m_renderProfiler->ExitProfileSection();

   #ifdef MSVC_CONCURRENCY_VIEWER
   delete tagSpan;
   #endif
}

void Player::FinishFrame()
{
   m_physics->OnFinishFrame();

   if (GetProfilingMode() != PF_DISABLED)
      m_renderer->m_gpu_profiler.EndFrame();

   // Update FPS counter
   m_fps = (float) (1e6 / m_logicProfiler.GetSlidingAvg(FrameProfiler::PROFILE_FRAME));


   #ifndef ACCURATETIMERS
      ApplyDeferredTimerChanges();
      FireTimers(m_time_msec);
   #elif !defined(ENABLE_BGFX)
      // Not applied for BGFX as physics & input sync is managed more cleanly in the main (multithreaded) loop
      if (m_videoSyncMode != VideoSyncMode::VSM_FRAME_PACING)
         m_pininput.ProcessInput(); // trigger input events mainly for VPM<->VP roundtrip
   #endif

   // Detect & fire end of music events
   if (IsPlaying())
   {
      bool musicPlaying = m_audioPlayer->IsMusicPlaying();
      if (m_musicPlaying && !musicPlaying)
         m_ptable->FireVoidEvent(DISPID_GameEvents_MusicDone);
      m_musicPlaying = musicPlaying;
   }

   // Pause after performing a simulation step
   if ((m_pauseTimeTarget > 0) && (m_pauseTimeTarget <= m_time_msec))
      SetPlayState(false);

   // Memory clean up for balls that may have been destroyed from scripts
   for (Ball *const pBall : m_vballDelete)
   {
      pBall->RenderRelease();
      pBall->TimerRelease();
      pBall->Release();
      RemoveFromVectorSingle(m_ptable->m_vedit, static_cast<IEditable *>(pBall));
      RemoveFromVectorSingle(m_vhitables, static_cast<IEditable *>(pBall));
   }
   m_vballDelete.clear();

   // Crash back to the editor
   if (m_ptable->m_pcv->m_scriptError)
   {
      PLOGE << "Script error detected, closing player";
      // Stop playing (send close window message)
      if (m_ptable->m_liveBaseTable)
         m_ptable->m_liveBaseTable->m_pcv->m_scriptError = true;
#ifndef __STANDALONE__
      m_closing = CS_STOP_PLAY;
#else
      m_closing = CS_CLOSE_APP;
#endif
   }

   // Close requested with user input
   if (m_closing == CS_USER_INPUT)
   {
      m_closing = CS_PLAYING;
      if (g_pvp->m_disable_pause_menu)
         m_closing = CS_STOP_PLAY;
      else {
         m_liveUI->OpenMainSplash();
      }
   }

   // Brute force stop: blast into space
   if (m_closing == CS_FORCE_STOP)
      exit(-9999); 

   // Open debugger window
   if (m_showDebugger && !g_pvp->m_disable_pause_menu && !m_ptable->IsLocked())
   {
      m_debugMode = true;
      m_showDebugger = false;

#ifndef __STANDALONE__
      if (!m_debuggerDialog.IsWindow())
      {
         m_debuggerDialog.Create(m_playfieldWnd->GetNativeHWND());
         m_debuggerDialog.ShowWindow();
      }
      else
         m_debuggerDialog.SetForegroundWindow();

      EndDialog( g_pvp->GetHwnd(), ID_DEBUGWINDOW );
#endif
   }

   #ifdef _MSC_VER
      // Legacy hacky Win32 focus management: keep VPX focused & overlayed by the ancillary COM created window
      // This is very hacky and does not seem to always work (we are requesting focus but also ask these window to stay on top of us as an overlay)
      // This also means that user interaction with these ancillary windows is disabled during the first seconds after starting a table which is nothing but intuitive
      // Finally, this means that we are doing the z ordering of these windows in between themselves (for example B2S DMD vs Freezy's DMD) which is not clean too...
      // Window priority order is defined by the order of names in the overlaylist array below
      // The clean way of handling this is by using windows managed by VPX through plugins & ancillary window rendering support (overlays are rendered inside the containing window)
      if (m_time_msec < 3000)
      {
         static const std::array<string, 15> overlaylist {
            // Backglass overlays
            "B2S Backglass Server"s, "B2S Backglass"s, "B2S Background"s, "Form1"s, // B2S, including legacy 'B2S Background' and 'Form1' windows
            "PUPSCREEN2"s, "PUPSCREEN0"s, // PinUp Player, including topper (after backglass, if overlayed over backglass)
            "pygame"s, // PROC controller
            // DMD & alpha segment overlays
            "formDMD"s, // Not sure which one is this ?
            "B2S DMD"s, // B2S (usually 16:9 DMD, eventually overlayed by Freezy's or VPinMAME DMD)
            "PUPSCREEN5"s, "PUPSCREEN1"s, // PinUp Player DMD display (16:9 FullDMD then 4:1 standard DMD)
            "VPinMAME"s, // VPinMAME
            "Virtual Alphanumeric Display"s, "Virtual DMD"s, // Freezy's ExtDMD (DMD but also windows for alpha segment displays)
         };
         for (const string &windowtext : overlaylist)
         {
            HWND hVPMWnd = FindWindow(nullptr, windowtext.c_str());
            if (hVPMWnd == nullptr)
               hVPMWnd = FindWindow(windowtext.c_str(), nullptr);
            if (hVPMWnd != nullptr && IsWindowVisible(hVPMWnd))
            {
               // Make sure the window is always on top of us, but does not take focus away from us (no activation flag, and not using BringWindowToTop which request focus)
               SetWindowPos(hVPMWnd, HWND_TOPMOST, 0, 0, 0, 0, (SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE));
               // Keep input focus on the VPX playfield window
               // TODO With the latest changes (early hiding of editor window, cleaner focus management), do we really need this anymore ? Not doing it would allow user interaction with ancillary windows
               if (GetForegroundWindow() == hVPMWnd)
               {
                  PLOGI << "Ancillary overlay window '" << windowtext << "' has taken input focus, keeping focus on playfield.";
                  m_playfieldWnd->RaiseAndFocus();
               }
            }
         }
      }
   #endif
}

void Player::OnAuxRendererChanged(const unsigned int msgId, void* userData, void* msgData)
{
   Player * const me = static_cast<Player *>(userData);
   const MsgPluginAPI *m_msgApi = &MsgPI::MsgPluginManager::GetInstance().GetMsgAPI();
   for (int i = 0; i <= VPXWindowId::VPXWINDOW_Topper; i++)
   {
      const VPXWindowId window = (VPXWindowId) i;
      const string section = window == VPXWindowId::VPXWINDOW_Backglass ? "Backglass"s
                           : window == VPXWindowId::VPXWINDOW_ScoreView ? "ScoreView"s
                                                                        : "Topper"s;
      GetAncillaryRendererMsg getAuxRendererMsg { window, 0, 0, nullptr };
      m_msgApi->BroadcastMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), me->m_getAuxRendererId, &getAuxRendererMsg);
      me->m_ancillaryWndRenderers[window].resize(getAuxRendererMsg.count);
      getAuxRendererMsg = { window, getAuxRendererMsg.count, 0, me->m_ancillaryWndRenderers[window].data() };
      m_msgApi->BroadcastMsg(VPXPluginAPIImpl::GetInstance().GetVPXEndPointId(), me->m_getAuxRendererId, &getAuxRendererMsg);
      for (const auto& renderer : me->m_ancillaryWndRenderers[window])
         Settings::GetRegistry().Register(std::make_unique<VPX::Properties::IntPropertyDef>(section, "Priority."s.append(renderer.id), ""s, ""s, false, 0, 1000, 0));
      std::ranges::sort(me->m_ancillaryWndRenderers[window],
         [&](const AncillaryRendererDef &a, const AncillaryRendererDef &b)
         {
            int pa = me->m_ptable->m_settings.GetInt(Settings::GetRegistry().GetPropertyId(section, "Priority."s.append(a.id)).value());
            int pb = me->m_ptable->m_settings.GetInt(Settings::GetRegistry().GetPropertyId(section, "Priority."s.append(b.id)).value());
            return pa > pb; // Sort in descending order (first is the most wanted)
         });
      std::erase_if(me->m_ancillaryWndRenderers[window],
         [section, me](const AncillaryRendererDef &a) { return me->m_ptable->m_settings.GetInt(Settings::GetRegistry().GetPropertyId(section, "Priority."s.append(a.id)).value()) < 0; });
   }
}

void Player::UpdateVolume()
{
   m_audioPlayer->SetMainVolume(m_PlayMusic ? dequantizeSignedPercent(m_MusicVolume) : 0.f, m_PlaySound ? dequantizeSignedPercent(m_SoundVolume) : 0.f);
   // PinMAME Volume is a dB value (0 = native, like the VPinMAME tilde-OSD bar).
   // Convert to a linear gain: 10^(dB/20). +6 dB = x2.0, -6 dB = x0.5.
   m_audioPlayer->SetPluginStreamGain(powf(10.0f, m_PinmameVolume / 20.0f));
}

void Player::OnAudioUpdated(const unsigned int msgId, void* userData, void* msgData)
{
   Player *me = static_cast<Player *>(userData);
   AudioUpdateMsg &msg = *static_cast<AudioUpdateMsg *>(msgData);
   if (me->m_replayRecorder && msg.buffer != nullptr && msg.bufferSize != 0)
      me->m_replayRecorder->OnRomAudio(msg); // record controller PCM (music/callouts)
   if (msg.buffer != nullptr && msg.sampleRate > 0)
      me->WatchGameSpeed(static_cast<double>(msg.bufferSize)
         / (msg.sampleRate * (msg.type == CTLPI_AUDIO_SRC_BACKGLASS_MONO ? 1 : 2) * (msg.format == CTLPI_AUDIO_FORMAT_SAMPLE_INT16 ? 2 : 4)));
   const auto &entry = me->m_audioStreams.find(msg.id.id);
   if (entry != me->m_audioStreams.end() && me->m_audioPlayer->IsOpened(entry->second))
   {
      VPX::AudioPlayer::AudioStreamID const stream = entry->second;
      if (msg.buffer != nullptr && msg.bufferSize != 0)
      {
         me->m_audioPlayer->SetStreamVolume(stream, msg.volume);
         me->m_audioPlayer->EnqueueStream(stream, msg.buffer, msg.bufferSize);
      }
      else
      {
         me->m_audioPlayer->CloseAudioStream(stream, false);
         me->m_audioStreams.erase(entry);
      }
   }
   else if (msg.buffer != nullptr)
   {
      MsgEndpointInfo info;
      MsgPI::MsgPluginManager::GetInstance().GetMsgAPI().GetEndpointInfo(msg.id.endpointId, &info);
      const int nChannels = (msg.type == CTLPI_AUDIO_SRC_BACKGLASS_MONO) ? 1 : 2;
      VPX::AudioPlayer::AudioStreamID const stream = me->m_audioPlayer->OpenAudioStream("Plugin."s + info.name + '.' + std::to_string(msg.id.resId), static_cast<int>(msg.sampleRate), nChannels, msg.format == CTLPI_AUDIO_FORMAT_SAMPLE_FLOAT);
      if (stream)
      {
         me->m_audioStreams[msg.id.id] = stream;
         me->m_audioPlayer->SetStreamVolume(stream, msg.volume);
         me->m_audioPlayer->EnqueueStream(stream, msg.buffer, msg.bufferSize);
      }
   }
}

void Player::PauseMusic()
{
   if (m_pauseMusicRefCount == 0)
      m_audioPlayer->PauseMusic();
   m_pauseMusicRefCount++;
}

void Player::UnpauseMusic()
{
   m_pauseMusicRefCount--;
   if (m_pauseMusicRefCount == 0)
      m_audioPlayer->UnpauseMusic();
   else if (m_pauseMusicRefCount < 0)
      m_pauseMusicRefCount = 0;
}

#ifdef PLAYBACK
float Player::ParseLog(LARGE_INTEGER *pli1, LARGE_INTEGER *pli2)
{
   char szLine[MAXSTRING];
   float dtime = 0.45f;

   while (1)
   {
      int c=0;

      while ((szLine[c] = getc(m_fplaylog)) != '\n')
      {
         if (szLine[c] == EOF)
         {
            fclose(m_fplaylog);
            m_playback = false;
            m_fplaylog = nullptr;
            return dtime;
         }
         c++;
      }

      char szWord[64];
      char szSubWord[64];
      int index;
      sscanf_s(szLine, "%s",szWord, (unsigned)_countof(szWord));

      if (szWord == "Key"s)
      {
         sscanf_s(szLine, "%s %s %d",szWord, (unsigned)_countof(szWord), szSubWord, (unsigned)_countof(szSubWord), &index);
         CComVariant rgvar[1] = { CComVariant(index) };
         DISPPARAMS dispparams = { rgvar, nullptr, 1, 0 };
         g_pplayer->m_ptable->FireDispID(szSubWord == "Down"s ? DISPID_GameEvents_KeyDown : DISPID_GameEvents_KeyUp, &dispparams);
      }
      else if (szWord == "Physics"s)
      {
         sscanf_s(szLine, "%s %s %f",szWord, (unsigned)_countof(szWord), szSubWord, (unsigned)_countof(szSubWord), &dtime);
      }
      else if (szWord == "Frame"s)
      {
         int a,b,c,d;
         sscanf_s(szLine, "%s %s %f %u %u %u %u",szWord, (unsigned)_countof(szWord), szSubWord, (unsigned)_countof(szSubWord), &dtime, &a, &b, &c, &d);
         pli1->HighPart = a;
         pli1->LowPart = b;
         pli2->HighPart = c;
         pli2->LowPart = d;
      }
      else if (szWord == "Step"s)
      {
         int a,b,c,d;
         sscanf_s(szLine, "%s %s %u %u %u %u",szWord, (unsigned)_countof(szWord), szSubWord, (unsigned)_countof(szSubWord), &a, &b, &c, &d);
         pli1->HighPart = a;
         pli1->LowPart = b;
         pli2->HighPart = c;
         pli2->LowPart = d;
      }
      else if (szWord == "End"s)
      {
         return dtime;
      }
   }
}

#endif
