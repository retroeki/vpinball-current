// license:GPLv3+

#pragma once

#include "unordered_dense.h"

#include "Texture.h"
#include "Sampler.h"
#include "typedefs3D.h"

class RenderDevice;

class TextureManager final
{
public:
   TextureManager(RenderDevice& rd) : m_rd(rd)
   { }

   ~TextureManager()
   {
      UnloadAll();
   }

   void AddPlaceHolder(ITexManCacheable* memtex);
   void AddPendingUpload(ITexManCacheable* memtex);
   // forDrawing: false when it only is put in the GPU's memory ahead of time, see IsDrawn
   std::shared_ptr<Sampler> LoadTexture(ITexManCacheable* const memtex, const bool force_linear_rgb, const bool forDrawing = true);
   void SetDirty(ITexManCacheable* memtex);
   void UnloadTexture(ITexManCacheable* memtex);
   void UnloadAll();

   vector<ITexManCacheable*> GetLoadedTextures() const;
   bool IsLinearRGB(ITexManCacheable* memtex) const;
   bool IsDrawn(ITexManCacheable* memtex) const; // Whether something was drawn with it, and not only loaded

private:
   struct MapEntry
   {
      std::shared_ptr<Sampler> sampler = nullptr;
      std::shared_ptr<Sampler> linearSampler = nullptr;
      ITexManCacheable* tex = nullptr;
      bool isPlaceHolder = false;
      bool dirty = false;
      bool drawn = false;
      std::shared_ptr<const class BaseTexture> pendingUpload;
   };
   RenderDevice& m_rd;
   ankerl::unordered_dense::map<uint64_t, MapEntry> m_map;
   typedef ankerl::unordered_dense::map<uint64_t, MapEntry>::iterator Iter;
   typedef ankerl::unordered_dense::map<uint64_t, MapEntry>::const_iterator CIter;
};
