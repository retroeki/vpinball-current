// license:GPLv3+

#pragma once

// How far to each side of its centre a one-way gate holds back a ball that comes from the closed side.
//
// Up to 10.8 the whole length counts, and the radius of a ball. With the physics of Visual Pinball 10.9 it is the wire or
// plate that hangs in the gate, and the radius of a ball. A table made for 10.9 can leave a way past the end of a gate that
// is closed with the old width, and a ball lies there for good (Ghostbusters LE, the way out of the bumpers).
// The widths are those of HitGate::GetLaminaShape in 10.9, for a gate with the length 1. Test: tests/test-gate-reach.cpp
inline float OneWayGateReach(const int gateType, const float length, const bool physics109)
{
   constexpr float ballRadius = 25.f; // PHYS_SKIN
   if (!physics109)
      return length * 0.5f + ballRadius;
   float halfWidth;
   switch (gateType)
   {
   case 1: halfWidth = 0.240f; break; // GateWireW
   case 2: halfWidth = 0.216f; break; // GateWireRectangle
   case 4: halfWidth = 0.161f; break; // GateLongPlate
   default: halfWidth = 0.236f; break; // GatePlate
   }
   return halfWidth * length + ballRadius;
}
