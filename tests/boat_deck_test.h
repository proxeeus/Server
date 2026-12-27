#ifndef __EQEMU_TESTS_BOAT_DECK_H
#define __EQEMU_TESTS_BOAT_DECK_H

#include "cppunit/cpptest.h"
#include "../zone/boat_deck.h"

#include <cmath>

// zone/boat_deck.h, and one real trip: Firiona Vie to Timorous Deep, 2026-12-27.
class BoatDeckTest : public Test::Suite {
	typedef void (BoatDeckTest::*TestFunction)(void);

public:
	BoatDeckTest()
	{
		TEST_ADD(BoatDeckTest::ThereAndBack);
		TEST_ADD(BoatDeckTest::HeadingIsTheZones);
		TEST_ADD(BoatDeckTest::RiderTurnsWithTheHull);
		TEST_ADD(BoatDeckTest::RealTripKeepsItsPlace);
		TEST_ADD(BoatDeckTest::RealPlacesAreOnTheShip);
		TEST_ADD(BoatDeckTest::SpotsAreKeptApart);
		TEST_ADD(BoatDeckTest::RidersShareSpotsEvenly);
	}

private:
	static bool Near(float a, float b, float tolerance = 0.05f) { return std::fabs(a - b) <= tolerance; }

	void ThereAndBack()
	{
		for (float h = -512.0f; h <= 1024.0f; h += 37.0f) {
			const BoatDeck::Point p{ 1399.0f, -4419.0f, -66.9f };
			const auto at   = BoatDeck::ToDeck(1327.0f, -4566.0f, h, p);
			const auto back = BoatDeck::ToZone(1327.0f, -4566.0f, h, at);
			TEST_ASSERT(Near(back.x, p.x) && Near(back.y, p.y) && back.z == p.z);
		}
	}

	// 0 = +y, 128 = +x (CalculateHeadingToTarget)
	void HeadingIsTheZones()
	{
		const BoatDeck::Spot bow{ 10.0f, 0.0f, 0.0f };
		auto p = BoatDeck::ToZone(0.0f, 0.0f, 0.0f, bow);
		TEST_ASSERT(Near(p.x, 0.0f) && Near(p.y, 10.0f));
		p = BoatDeck::ToZone(0.0f, 0.0f, 128.0f, bow);
		TEST_ASSERT(Near(p.x, 10.0f) && Near(p.y, 0.0f));
		TEST_ASSERT(Near(BoatDeck::Normalize(-139.9f), 372.1f) && Near(BoatDeck::Normalize(512.0f), 0.0f));
	}

	void RiderTurnsWithTheHull()
	{
		const BoatDeck::Spot a{ 5.0f, 80.0f, 1.0f }, b{ -20.0f, 78.0f, 1.0f };
		for (float h = 0.0f; h < 512.0f; h += 11.0f) {
			const auto pa = BoatDeck::ToZone(100.0f, 200.0f, h, a), pb = BoatDeck::ToZone(100.0f, 200.0f, h, b);
			TEST_ASSERT(Near(std::hypot(pa.x - pb.x, pa.y - pb.y), BoatDeck::FlatDistance(a, b)));
		}
	}

	// Two places on the way, from the server's boat and the client's own report:
	// the player stood ~80 to the right of the ship's middle on both courses.
	void RealTripKeepsItsPlace()
	{
		const auto course = [](float x0, float y0, float x1, float y1) {
			return BoatDeck::Normalize(std::atan2(x1 - x0, y1 - y0) * 256.0f / 3.14159265f);
		};
		const auto south = BoatDeck::ToDeck(-150.4f, -5289.4f, course(-201.8f, -5133.6f, -150.4f, -5289.4f), { -228.0f, -5305.0f, 0.0f });
		const auto west  = BoatDeck::ToDeck(1022.9f, -4489.0f, course(1185.6f, -4507.4f, 1022.9f, -4489.0f), { 1035.0f, -4410.0f, 0.0f });
		TEST_ASSERT(Near(south.right, 78.6f, 0.5f));
		TEST_ASSERT(Near(west.right, 79.9f, 3.0f));
	}

	// Places from the logs of both trips.  With a deck of 150 the player was
	// taken for ashore under way, and for standing on the skiff below.
	void RealPlacesAreOnTheShip()
	{
		// Timorous Deep: at the arrival, and at the skiffs' stop, 240 from the middle
		TEST_ASSERT(BoatDeck::Fit(false, std::hypot(-1889.0f + 1800.0f, -2327.0f + 2300.0f), 59.0f + 20.0f) < 1.0f);
		const float ship = BoatDeck::Fit(false, std::hypot(-2322.0f + 2187.1f, -4186.0f + 3987.7f), 71.7f + 20.0f);
		TEST_ASSERT(ship < 1.0f);
		// A skiff moored right below: not that one, however near
		TEST_ASSERT(BoatDeck::Fit(true, 5.0f, 71.7f + 4.3f) > 1.0f);
		// Standing on that skiff, with the ship beside it
		TEST_ASSERT(BoatDeck::Fit(true, 10.0f, 5.0f) < BoatDeck::Fit(false, 200.0f, 20.0f));
		// Firiona Vie: gangway and deck, whatever height the server's ship is at
		for (float ship_z : { -148.5f, -126.0f }) {
			TEST_ASSERT(BoatDeck::Fit(false, 160.0f, -106.1f - ship_z) < 1.0f);
			TEST_ASSERT(BoatDeck::Fit(false, 100.0f, -66.9f - ship_z) < 1.0f);
		}
	}

	void SpotsAreKeptApart()
	{
		std::vector<BoatDeck::Spot> spots;
		for (int i = 0; i < 200; ++i) {
			BoatDeck::AddSpot(spots, { static_cast<float>(i), 0.0f, 0.0f });
		}
		TEST_ASSERT(spots.size() == BoatDeck::kMaxSpots);
		TEST_ASSERT(spots.back().fwd > 190.0f); // the newest are kept
		for (size_t i = 1; i < spots.size(); ++i) {
			TEST_ASSERT(BoatDeck::FlatDistance(spots[i - 1], spots[i]) >= BoatDeck::kSpotGap);
		}
	}

	void RidersShareSpotsEvenly()
	{
		std::vector<BoatDeck::Spot> spots;
		for (int i = 0; i < 6; ++i) {
			BoatDeck::AddSpot(spots, { i * 7.0f, 0.0f, 0.0f });
		}
		// The player stands on the last one: the first five bots get the others,
		// and nobody is ever further than `reach` from known deck.
		for (float reach : { 2.0f, 5.0f }) {
			std::vector<BoatDeck::Spot> taken{ spots.back() };
			for (int bot = 0; bot < 71; ++bot) {
				const auto at = BoatDeck::Pick(spots, taken, reach);
				float nearest = 1.0e6f;
				for (const auto& s : spots) {
					nearest = std::min(nearest, BoatDeck::FlatDistance(s, at));
				}
				TEST_ASSERT(nearest <= reach + 0.01f);
				if (bot < 5) {
					TEST_ASSERT(nearest == 0.0f && BoatDeck::FlatDistance(at, spots.back()) > 1.0f);
				}
				taken.push_back(at);
			}
		}
	}
};

#endif
