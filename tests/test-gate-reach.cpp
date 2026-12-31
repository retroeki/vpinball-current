// How wide a one-way gate is for a ball it holds back (src/physics/GateReach.h). Tables made for the physics of Visual Pinball
// 10.9 say so in their file; there only the wire or plate of the gate is in the way, not the whole length it is drawn from.
//
//    g++ -std=c++20 -Isrc tests/test-gate-reach.cpp -o /tmp/tgr && /tmp/tgr
#include "physics/GateReach.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

typedef unsigned short WORD;
struct Vertex3D_NoTex2 { float x, y, z, nx, ny, nz, tu, tv; };
#include "meshes/gateWireMesh.h"
#include "meshes/gateWireRectangleMesh.h"
#include "meshes/gatePlateMesh.h"
#include "meshes/gateLongPlateMesh.h"

static int failures = 0;
static void check(const bool ok, const std::string& what)
{
   printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
   failures += !ok;
}

// The half width of the wire or plate in the model of a gate with the length 1: what hangs in the lower half. The axle at the
// top is wider, but balls roll below it.
template <size_t N> static float HalfWidth(const Vertex3D_NoTex2 (&mesh)[N])
{
   float low = 0.f, w = 0.f;
   for (const Vertex3D_NoTex2& v : mesh)
      low = std::min(low, v.z);
   for (const Vertex3D_NoTex2& v : mesh)
      if (v.z < low * 0.5f)
         w = std::max(w, fabsf(v.x));
   return w;
}

// How far along a gate a ball is, from the gate's centre
static float Along(const float cx, const float cy, const float rotation, const float x, const float y)
{
   const float r = rotation * (float)(M_PI / 180.);
   return fabsf((x - cx) * cosf(r) + (y - cy) * sinf(r));
}

int main()
{
   constexpr float ball = 25.f;

   // Tables without the mark, all that were made before 10.9: as it always was
   for (int type = 1; type <= 4; type++)
      check(OneWayGateReach(type, 108.f, false) == 54.f + ball, "no mark, type " + std::to_string(type) + ": the whole length and a ball's radius");

   // With the mark: the wire or plate that can be seen
   const float seen[4] = { HalfWidth(gateWire), HalfWidth(gateWireRectangleMesh), HalfWidth(gatePlateMesh), HalfWidth(gateLongPlateMesh) };
   for (int type = 1; type <= 4; type++)
   {
      const float reach = OneWayGateReach(type, 100.f, true) - ball, model = seen[type - 1] * 100.f;
      check(fabsf(reach - model) < 1.f, "10.9, type " + std::to_string(type) + ": " + std::to_string(reach) + ", the model has " + std::to_string(model));
   }

   // Ghostbusters LE (2016): a ball that came out of the bumpers lay on Gate5 and never left, seen on a Galaxy Z Flip5 on 2026-12-31
   const float lay = Along(614.0f, 756.6f, 24.f, 680.f, 758.f);
   check(OneWayGateReach(2, 108.f, false) > lay, "Ghostbusters, no 10.9: the ball is held where it was seen");
   check(OneWayGateReach(2, 108.f, true) < lay, "Ghostbusters, 10.9: the ball gets past the end of the gate");
   check(OneWayGateReach(2, 108.f, true) > Along(614.0f, 756.6f, 24.f, 640.f, 745.f), "Ghostbusters, 10.9: a ball on the wire itself is still held");

   printf(failures ? "%d FAILED\n" : "ALL PASS\n", failures);
   return failures != 0;
}
