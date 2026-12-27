#ifndef EQEMU_ZONE_TRILOGY_MOTION_H
#define EQEMU_ZONE_TRILOGY_MOTION_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

// How the v29c client moves another spawn between two 0xa120 rows, and when a
// moving bot needs a new one.  Pure functions, so the unit tests can replay the
// client against them (tests/trilogy_motion_test.h).
//
// A row SNAPS the spawn onto whole-unit x/y and sets its velocity to the row's
// delta word (eqgame.exe 0x4a3717).  Then, every frame (0x4e12be), dt = ms x 0.02:
//   on the ground:  v = F v + A speed (cos h, sin h)     A = 0.8, F = 0.625
//   in the air:     v = 0.99 v, no acceleration: it does not walk
//   pos += dt v
// "In the air" is feet more than 0.5 above the ground (0x4b41a6).
namespace TrilogyMotion {

constexpr float kDtPerSec    = 1000.0f * 0.02f; // ds:0x535130
constexpr float kAccel       = 0.8f;            // ds:0x6b6410
constexpr float kFriction    = 0.625f;          // ds:0x6b640c, halved for a moving type-1 spawn
constexpr float kByteToSpeed = 0.1f;            // ds:0x5352ec
constexpr float kDeltaToWire = 16.0f;           // ds:0x5356b4 = 1/16

// Units a second per unit of server speed (MoveToCommand::Process).
constexpr float kServerUps = 0.4f * 1.45f;

// The client holds a spawn's middle this far above its feet, per unit of size
// (0x4bc9ba), whatever its race; only boats and a few others differ.
constexpr float kClientHeight = 0.2f * 3.125f;

// Units a second the client walks a spawn per unit of the anim byte.
constexpr float UpsPerByte(bool npc_wire_type)
{
	return kDtPerSec * kAccel * kByteToSpeed / (1.0f - (npc_wire_type ? kFriction * 0.5f : kFriction));
}

// The nearest server speed a client can show for a player-type spawn: only
// every 7.36th exists on the wire.  A bot moved at any other speed drifts off
// the client's picture and is pulled along its path again and again.
inline int ClientSpeed(int speed)
{
	if (speed <= 0) {
		return speed;
	}
	const float step = UpsPerByte(false) / kServerUps;
	return static_cast<int>(std::lround(std::max(1L, std::lround(speed / step)) * step));
}

inline int SpeedForUps(float ups, int steps = 0)
{
	const long byte = std::max(1L, std::lround(ups / UpsPerByte(false)) + steps);
	return static_cast<int>(std::lround(byte * UpsPerByte(false) / kServerUps));
}

inline float HeadingRadians(int8_t wire_heading)
{
	return static_cast<float>(static_cast<uint8_t>(wire_heading)) * 2.0f * (2.0f * 3.14159265f / 512.0f);
}

// The velocity a spawn has at this anim byte, as the row's delta word.  With 0
// there, every row stops it dead and it has to pick up speed again: for a
// player-type spawn 0.7 units lost at 60 frames a second, 1.4 at 30, on every
// row; less for an NPC, whose lower friction gets it going sooner.
inline void WalkDelta(int8_t wire_heading, int8_t anim, bool npc_wire_type, int32_t& dx, int32_t& dy)
{
	const float byte = npc_wire_type ? static_cast<float>(static_cast<uint8_t>(anim)) : static_cast<float>(anim);
	const float v    = UpsPerByte(npc_wire_type) / kDtPerSec * byte * kDeltaToWire;
	const float h = HeadingRadians(wire_heading);
	dx = static_cast<int32_t>(std::lround(std::sin(h) * v));
	dy = static_cast<int32_t>(std::lround(std::cos(h) * v));
}

// How fast a v29c player really goes, from what its client reports of itself.
// The anim byte is its speed x 10 CUT to a whole number: a plain run, 0.70, comes
// in as 6, and with Spirit of Wolf 1.085 as 10.  The velocity next to it is not
// cut, but it is still low while the player picks up speed.
inline float ReportedUps(int8_t anim, int32_t dx, int32_t dy)
{
	const float byte = std::fabs(static_cast<float>(anim));
	const float v    = std::hypot(static_cast<float>(dx), static_cast<float>(dy)) / kDeltaToWire * kDtPerSec;
	return std::clamp(v, byte * UpsPerByte(false), (byte + 1.0f) * UpsPerByte(false));
}

// The speeds we give a v29c player in its spawn (its client moves at them).
constexpr float kPlayerWalkSpeed = 0.46f;
constexpr float kPlayerRunSpeed  = 0.70f;

// The server speed that is as fast as a player at one of these (0x4d6f06: the
// client moves at them as they are, 0.70 = 29.9 units a second).
inline int ServerSpeed(float player_speed)
{
	return static_cast<int>(std::lround(player_speed / kByteToSpeed * UpsPerByte(false) / kServerUps));
}

// Is it going faster than it can walk?  To either speed the client adds the
// movement spells as a share of the RUN speed (0x420046): with Spirit of Wolf
// (55) it walks at 0.845.  Backwards it always walks (0x4d6f08).  A "no" proves
// nothing: an overloaded or badly hurt player runs slower (0x41bb36).
inline bool IsRunning(int8_t anim, int32_t dx, int32_t dy, int movement_bonus)
{
	const float walk = kPlayerWalkSpeed + kPlayerRunSpeed * static_cast<float>(movement_bonus) / 100.0f;
	return anim > 0 && ReportedUps(anim, dx, dy) * kByteToSpeed / UpsPerByte(false) > walk + 0.05f;
}

struct Row {
	int16_t  x       = 0;
	int16_t  y       = 0;
	int8_t   heading = 0;
	int8_t   anim    = 0;
	uint64_t sent_ms = 0; // 0: never sent
};

// Where the client draws the spawn now, from the last row it got.
inline void Predict(const Row& r, bool npc_wire_type, uint64_t now_ms, float& x, float& y)
{
	x = static_cast<float>(r.x);
	y = static_cast<float>(r.y);
	if (r.anim == 0 || now_ms <= r.sent_ms) {
		return;
	}
	// The client stops stepping a spawn that has had no row for 12 s (0x2ee1).
	const float secs = static_cast<float>(std::min<uint64_t>(now_ms - r.sent_ms, 12000)) / 1000.0f;
	const float anim = npc_wire_type ? static_cast<float>(static_cast<uint8_t>(r.anim)) : static_cast<float>(r.anim);
	const float dist = UpsPerByte(npc_wire_type) * anim * secs;
	const float h    = HeadingRadians(r.heading);
	x += std::sin(h) * dist;
	y += std::cos(h) * dist;
}

constexpr float    kDriftUnits  = 2.0f;
constexpr uint64_t kMinRowMs    = 100;
constexpr uint64_t kSmallTurnMs = 250;
constexpr uint64_t kLiquidRowMs = 250;
constexpr uint64_t kStaleRowMs  = 5000;

// Does the client need a new row for this moving bot?  Only if its own picture
// is wrong: any row it does not need is a snap onto the grid.  `x`, `y` is the
// true position, `now` the row that would be sent.
inline bool NeedsRow(const Row& last, const Row& now, float x, float y, bool in_liquid, uint64_t now_ms)
{
	if (last.sent_ms == 0 || (last.anim == 0) != (now.anim == 0)) {
		return true; // never shown, or set off
	}
	const uint64_t age = now_ms > last.sent_ms ? now_ms - last.sent_ms : 0;
	if (age < kMinRowMs) {
		return false;
	}
	if (age >= kStaleRowMs || last.anim != now.anim) {
		return true;
	}
	if (in_liquid && age >= kLiquidRowMs) {
		return true; // other physics there (0x4e12be, +0x99 5..10): not predicted
	}
	int turn = static_cast<int>(static_cast<uint8_t>(now.heading)) - static_cast<int>(static_cast<uint8_t>(last.heading));
	turn     = std::abs(turn > 128 ? turn - 256 : turn < -128 ? turn + 256 : turn);
	if (turn >= 7 || (turn >= 2 && age >= kSmallTurnMs)) {
		return true;
	}
	float px, py;
	Predict(last, false, now_ms, px, py);
	return (px - x) * (px - x) + (py - y) * (py - y) > kDriftUnits * kDriftUnits;
}

} // namespace TrilogyMotion

#endif
