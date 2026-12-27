#ifndef EQEMU_ZONE_BOAT_DECK_H
#define EQEMU_ZONE_BOAT_DECK_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Standing on a ferry (Bots:RideBoats).  Pure functions, so the unit tests can
// check them (tests/boat_deck_test.h); the rest is in trilogy_deck.cpp.
//
// The v29c client carries whatever stands on a boat: it turns and moves it with
// the hull (eqgame.exe 0x4e0fc7 / 0x4e1109).  So a rider keeps one spot on the
// deck, and the server only works out where in the zone that spot is now.
//
// Height is the exception.  The client keeps the height a ship was spawned with
// and ignores the server's (0x4a3717, races 72 and 73), while the server's ship
// goes up and down by 20 units on its path.  A rider's height is therefore a
// height in the zone, taken from the player, and does not change on the way.
namespace BoatDeck {

struct Spot {
	float fwd   = 0.0f; // toward the bow
	float right = 0.0f;
	float z     = 0.0f; // in the zone, not above the boat
};

struct Point {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

// One mob's place on a boat.
struct Ride {
	uint16_t boat_id     = 0;    // 0: not on one
	Spot     at;
	float    heading     = 0.0f; // against the boat's
	float    set_heading = 0.0f; // the last heading we gave it: anything else is its own turn
	uint32_t seq         = 0;    // changes with every new place, so each client is told once
	uint32_t seen_ms     = 0;    // last carried; a ride nobody looks after lapses
	bool     loose       = false; // placed under way: gets a proper spot at the next stop
};

// 512 heading units to the turn, 0 = +y, 128 = +x.
inline float Radians(float heading) { return heading * 3.14159265f / 256.0f; }

inline float Normalize(float heading)
{
	heading = std::fmod(heading, 512.0f);
	return heading < 0.0f ? heading + 512.0f : heading;
}

inline Spot ToDeck(float boat_x, float boat_y, float boat_heading, const Point& p)
{
	const float s = std::sin(Radians(boat_heading)), c = std::cos(Radians(boat_heading));
	const float dx = p.x - boat_x, dy = p.y - boat_y;
	return { dx * s + dy * c, dx * c - dy * s, p.z };
}

inline Point ToZone(float boat_x, float boat_y, float boat_heading, const Spot& at)
{
	const float s = std::sin(Radians(boat_heading)), c = std::cos(Radians(boat_heading));
	return { boat_x + at.fwd * s + at.right * c, boat_y + at.fwd * c - at.right * s, at.z };
}

// How well a player at this distance from a boat's middle, and this far above
// it, could be on it: below 1 yes, and the lowest is the likeliest.  From the ride
// logs of 2026-12-27: on a ship players stood up to 240 from the middle and up to
// 95 above it.  Skiffs moor right below a ship's deck, so height tells them apart.
inline float Fit(bool skiff, float distance, float above)
{
	const bool height = skiff ? above > -15.0f && above < 30.0f : above > -30.0f && above < 160.0f;
	return height ? distance / (skiff ? 60.0f : 300.0f) : 1.0e6f;
}

// How far from it they are surely off.  Under way a client's ship is up to
// ~150 units from the server's.
constexpr float LostRange(bool skiff) { return skiff ? 120.0f : 500.0f; }

inline float FlatDistance(const Spot& a, const Spot& b) { return std::hypot(a.fwd - b.fwd, a.right - b.right); }

constexpr float  kSpotGap  = 4.0f;
constexpr size_t kMaxSpots = 24;

// Where the player has stood is deck for sure; nothing else is known about the
// hull.  Keeps the newest.
inline void AddSpot(std::vector<Spot>& spots, const Spot& at)
{
	for (const auto& s : spots) {
		if (FlatDistance(s, at) < kSpotGap && std::fabs(s.z - at.z) < 5.0f) {
			return;
		}
	}
	if (spots.size() >= kMaxSpots) {
		spots.erase(spots.begin());
	}
	spots.push_back(at);
}

// The n-th place around a spot, 0 the spot itself: a tight spiral, no wider
// than `reach`, which must still be deck.
inline Spot Around(const Spot& at, size_t n, float reach)
{
	if (n == 0) {
		return at;
	}
	const float r = std::min(reach, 1.5f * std::sqrt(static_cast<float>(n)));
	const float a = 2.39996f * static_cast<float>(n); // golden angle
	return { at.fwd + r * std::cos(a), at.right + r * std::sin(a), at.z };
}

// A place for one more rider: the spot with the fewest on it, the newest of
// those first.  `taken` holds the places of the others, the player's included.
inline Spot Pick(const std::vector<Spot>& spots, const std::vector<Spot>& taken, float reach)
{
	size_t best = 0, best_count = SIZE_MAX;
	for (size_t i = spots.size(); i-- > 0;) {
		const size_t count = static_cast<size_t>(std::count_if(taken.begin(), taken.end(), [&](const Spot& t) {
			return std::fabs(t.z - spots[i].z) < 5.0f && FlatDistance(t, spots[i]) <= std::max(reach, kSpotGap * 0.5f);
		}));
		if (count < best_count) {
			best       = i;
			best_count = count;
		}
	}
	return spots.empty() ? Spot{} : Around(spots[best], best_count, reach);
}

} // namespace BoatDeck

#endif
