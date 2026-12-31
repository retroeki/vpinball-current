// license:GPLv3+

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "ScriptBall.h"
#include "renderer/ViewSetup.h"

class HitBall;
class IEditable;
class Light;
class Player;

// Live versus: what the other player needs to see of this table, and the attacks they send here.
//
// Out: a layout once (flippers, lamps, a flat cut through the walls) and a small picture of the playfield, then a tiny
// snapshot 30 times a second (balls, flippers, lamps, power). The app sends them on; no network and no disk in here.
// In: attacks the app switches on and off. They work on the physics and the buttons, never on the table's script.
//
// Exists only while a table runs that was started with Configure(true).
class VersusLink final
{
public:
   enum Effect : uint32_t
   {
      WEAK = 1,  // tired flippers
      SWAP = 2,  // left and right flipper buttons change places
      PULL = 4,  // a magnet between the flippers
      SHAKE = 8, // the cabinet is shoved about
      HOLD = 16, // no attack: nobody can start a game before the match does
      SEEN = 32, // no attack: the loading screen goes, so no more photos, and the camera belongs to the player
   };

   // Any thread
   static void Configure(bool on)
   {
      s_effects.store(0);
      s_on.store(on);
   }
   static bool IsOn() { return s_on.load(std::memory_order_relaxed); }
   static std::string Layout();         // JSON; empty until the table has been running for a moment
   static std::vector<uint8_t> State(); // the newest snapshot; empty when there is none
   // What the other player sees of this table; empty: not taken yet. PICTURE_HEAD numbers, floats as their bits:
   //   0 width, 1 height of the pixels; 0 by 0 when there is no picture
   //   2 view: 3 rows of 4 that take a place on the table (x, y, z, 1) to u*w, v*w, w in one photo. All zero: no photos
   //   14 1 when there are distances, 15 the smallest, 16 the step from one to the next
   //   17 the side of the ball's photo or 0, 18 1 when a ball is drawn as round as it can be (ball anti stretch)
   //   19 0, or while more photos are to come how many were taken: the best so far is here
   // then width * height pixels, 0xAARRGGBB: a photo of the table from straight above, and below it another with the
   // flippers up. Without photos the flat playfield image, once. Then for every pixel of one photo how far away (w) what
   // is seen there is, two to a number, the low half first, counted in steps from 1, 0: nothing there. Then the ball.
   static std::vector<uint32_t> Picture();
   static constexpr int PICTURE_HEAD = 20;
   static void SetEffects(uint32_t effects); // also before the table is there
   // On an upright screen the table fills the room from top to bottom, shares of the height. At any time; 0: as it is.
   static void SetRoom(float top, float bottom);
   static int BallNumber(); // the ball being played, as the game or a script without a ROM counts it; 0: none, or not known
   // Of a game whose memory has no map but that the plugin can ask (SPIKE 1). Must match the PinMAME plugin's PinMAMEScores
   struct GameScores
   {
      int64_t scores[4];
      int count; // 0: not such a game
      int ball;  // 0 between games
   };
   static GameScores ReadGameScores(); // game thread

   // Render thread: the frame Photograph() asked for
   static bool IsCapture(const char *name);
   static void DeliverCapture(const char *name, const uint8_t *bgra, uint32_t width, uint32_t height, uint32_t pitch, bool yflip, bool swapRB, bool glDepth);

   // Game thread
   static void Create(Player *player);
   static void Destroy();
   void OnPhysicsCycle();               // every 1 ms cycle
   ViewSetup View(const ViewSetup &own, float aspect); // the camera: the player's own is only read, and stays as it is saved
   float MoveDown(const Matrix3D &worldViewProj) const; // the picture, by this share of the height
   void OnCamera(const Matrix3D &worldViewProj) // every frame
   {
      m_camera = worldViewProj;
      m_frames++;
   }
   bool Photographing() const { return m_shoot > Shoot::WAIT && m_shoot < Shoot::BACK; } // the score display stays out of it
   bool Hides(const HitBall *ball) const; // from the photos: the other player's app draws it
   bool TakingDepth() const { return m_shoot == Shoot::DEPTH; } // the depth buffer is shown instead of the picture
   bool Poses(const HitBall *ball, Vertex3Ds &where) const; // for its own photo this ball is drawn somewhere else
   void OnHit(const IEditable *part, const HitBall *ball); // a ball hit this part of the table; the ball may be unknown
   float FlipperStrength() const { return (m_effects.load(std::memory_order_relaxed) & WEAK) ? 0.55f : 1.f; }
   unsigned int FlipperAction(unsigned int action, unsigned int other, bool pressed); // the button the script gets
   bool Holds(unsigned int action, bool pressed, bool flipper); // the script does not get this one
   bool Holding() const { return (m_effects.load(std::memory_order_relaxed) & HOLD) != 0; }

private:
   explicit VersusLink(Player *player);

   void BuildLayout();
   void BuildPicture();
   void Photograph(uint32_t ms);
   void AskForFrame();
   uint32_t AskedFor() const;           // for so long already
   void TakeDown();
   void Rise(uint32_t ms);
   bool DepthFits() const;
   bool FindPose();
   bool BallShows() const;
   void EndPhoto(bool good, uint32_t ms);
   void Look();
   ViewSetup FromAbove(float aspect) const;
   ViewSetup InRoom(const ViewSetup &own, float aspect) const;
   bool Reach(const Matrix3D &worldViewProj, float &top, float &bottom) const;
   void RaiseFlippers(bool up);
   void HoldFlippers();
   bool BallsRest() const;
   static bool IsToy(const HitBall *ball);
   void TakeSnapshot(uint32_t ms);
   void Attacks(uint32_t ms);
   void ReadBallNumber();

   static std::atomic<bool> s_on;
   static std::atomic<uint32_t> s_effects;
   static std::atomic<float> s_roomTop, s_roomBottom;
   static std::mutex s_life;            // held while the app reads, so the table cannot close under it

   Player *const m_player;
   std::atomic<uint32_t> m_effects { 0 };
   uint32_t m_lastMs = 0;
   uint32_t m_nextSnapshotMs = 0;
   uint32_t m_nextShakeMs = 0;
   uint32_t m_nextBallMs = 0;
   ScriptBall m_scriptBall;
   std::atomic<int> m_ballNumber { 0 };
   uint32_t m_shakeSeed = 0x2545F491u;
   bool m_layoutBuilt = false;
   float m_drainX = 0.f, m_drainY = 0.f; // where the magnet sits
   float m_playBottom = 0.f, m_laneLeft = 0.f; // in play: above the flippers, and not beside them in the shooter lane
   float m_left = 0.f, m_top = 0.f, m_width = 1.f, m_height = 1.f;

   std::vector<const Light *> m_lamps;
   std::unordered_map<const HitBall *, uint8_t> m_ballIds;
   uint8_t m_nextBallId = 0;
   std::unordered_map<unsigned int, unsigned int> m_pressedAs; // the action a held flipper button was sent as
   std::unordered_map<const IEditable *, uint32_t> m_lastHitMs;
   uint32_t m_power = 0;                // hundredths; only goes up
   uint32_t m_shots = 0;

   std::mutex m_mutex;                  // guards what the app's threads read
   std::string m_layout;
   std::vector<uint8_t> m_snapshot;
   std::vector<uint8_t> m_scratch;      // game thread only
   std::vector<uint32_t> m_picture;
   int m_pictureW = 0, m_pictureH = 0;
   float m_view[12] = {};
   std::vector<uint32_t> m_pictureBall;
   std::vector<uint16_t> m_pictureDepth;
   bool m_pictureRound = false;
   bool m_pictureDone = false;
   int m_pictureMore = 0;

   bool m_above = true;                 // the camera; game thread, like all of these down to m_frame
   int m_frames = 0;                    // drawn since it moved
   float m_roomTop = 0.f, m_roomBottom = 1.f;
   bool m_inRoom = false;
   ViewSetup m_ownView, m_roomView;     // the player's, and what InRoom made of it
   float m_viewFor[3] = {};             // for this aspect and room
   enum class Shoot { WAIT, DEPTH, DOWN, BALL, RISE, UP, BACK, DONE };
   enum : int { NOTHING, ASKED, ARRIVED, FAILED };
   Shoot m_shoot = Shoot::WAIT;
   Matrix3D m_camera;
   uint32_t m_shootAt = 0;
   uint32_t m_askedAt = 0;              // SteadyMs()
   int m_photos = 0;
   std::vector<uint32_t> m_down;        // the photo with the flippers down, while the other one is taken
   std::vector<HitFlipper *> m_raised;
   bool m_played = false;               // somebody pressed a button of the game; a ball can hit things without that
   std::vector<unsigned int> m_held;    // the buttons that are down and that the script did not get
   int m_depths = 0;                    // how often the distances were asked for
   std::vector<uint16_t> m_depth;       // of one photo, see Picture
   int m_depthW = 0, m_depthH = 0;
   float m_depthView[12] = {};
   float m_depthNear = 0.f, m_depthStep = 0.f;
   const HitBall *m_posing = nullptr;
   Vertex3Ds m_pose;
   float m_poseRadius = 25.f;
   bool m_hideBalls = false;
   std::vector<uint32_t> m_ball;        // its photo, while the last one is taken
   float m_light = -1.f;                // how bright the best photo so far is
   bool m_deep = false;                 // and whether it has distances
   std::atomic<int> m_frame { NOTHING };
   Matrix3D m_frameCamera;              // from here on: written before m_frame says so
   const char *m_frameName = nullptr;
   std::vector<uint32_t> m_framePixels;
   std::vector<uint32_t> m_frameBall;
   std::vector<uint16_t> m_frameDepth;
   float m_frameNear = 0.f, m_frameStep = 0.f;
   int m_frameW = 0, m_frameH = 0;
   float m_frameView[12] = {};
};

extern VersusLink *g_versus; // game thread only
