#ifndef __EQEMU_TESTS_TRILOGY_MOTION_H
#define __EQEMU_TESTS_TRILOGY_MOTION_H

#include "cppunit/cpptest.h"
#include "../zone/trilogy_motion.h"

#include <cmath>
#include <functional>

// zone/trilogy_motion.h against a replay of the client's own step for a
// spawn: 0x4a3717 (row in), 0x4e12be (every frame), 0x4b41a6 (is it
// on the ground) and 0x415083 (lift it out of the ground).
class TrilogyMotionTest : public Test::Suite {
	typedef void (TrilogyMotionTest::*TestFunction)(void);

public:
	TrilogyMotionTest()
	{
		TEST_ADD(TrilogyMotionTest::ClientMovesAtPredictedSpeed);
		TEST_ADD(TrilogyMotionTest::RunnerIsToldFromWalker);
		TEST_ADD(TrilogyMotionTest::ServerSpeedsAreShowable);
		TEST_ADD(TrilogyMotionTest::RowKeepsTheStride);
		TEST_ADD(TrilogyMotionTest::StraightRunNeedsFewRows);
		TEST_ADD(TrilogyMotionTest::TurnIsShownAtOnce);
		TEST_ADD(TrilogyMotionTest::DownhillWalks);
		TEST_ADD(TrilogyMotionTest::LeaderSpeedIsNotCut);
		TEST_ADD(TrilogyMotionTest::LegsKeepThePlayersPace);
		TEST_ADD(TrilogyMotionTest::PlayerBotsRunLikePlayers);
		TEST_ADD(TrilogyMotionTest::NpcKeepsItsStride);
		TEST_ADD(TrilogyMotionTest::NpcWalksOverHills);
	}

private:
	using Ground = std::function<float(float, float)>;

	struct Client {
		float x = 0, y = 0, z = 0, h = 0, speed = 0, vx = 0, vy = 0, vz = 0; // z: the feet
		bool npc = false; // type-1 spawn
		Ground ground = [](float, float) { return 0.0f; };

		void Take(const TrilogyMotion::Row& r, float feet, bool with_delta)
		{
			x = r.x;
			y = r.y;
			z = feet;
			h = TrilogyMotion::HeadingRadians(r.heading);
			speed = (npc ? static_cast<uint8_t>(r.anim) : r.anim) * TrilogyMotion::kByteToSpeed;
			int32_t dx = 0, dy = 0;
			if (with_delta) {
				TrilogyMotion::WalkDelta(r.heading, r.anim, npc, dx, dy);
			}
			vx = dx / 16.0f;
			vy = dy / 16.0f;
			vz = 0;
		}

		bool Step(float ms) // true: it could walk
		{
			const float dt = std::min(ms * 0.02f, 3.0f);
			vz -= 0.4f * dt;
			const bool  walks = z + vz <= ground(x, y) + 0.501f;
			const float f     = (walks ? TrilogyMotion::kFriction : 0.99f) * (npc && (vx != 0 || vy != 0) ? 0.5f : 1.0f);
			const float a     = walks ? TrilogyMotion::kAccel : 0.0f;
			vx = f * vx + a * speed * std::sin(h);
			vy = f * vy + a * speed * std::cos(h);
			vz *= 0.99f;
			x += dt * vx;
			y += dt * vy;
			z += dt * vz;
			if (z < ground(x, y)) {
				z  = ground(x, y);
				vz = 0;
			}
			return walks;
		}
	};

	static TrilogyMotion::Row RowAt(float x, float y, float heading, int speed, uint64_t ms, bool npc = false)
	{
		TrilogyMotion::Row r;
		r.x       = static_cast<int16_t>(std::lround(x));
		r.y       = static_cast<int16_t>(std::lround(y));
		r.heading = static_cast<int8_t>(static_cast<uint8_t>(std::lround(heading / 2.0f) & 0xff));
		r.anim    = static_cast<int8_t>(std::lround(speed * TrilogyMotion::kServerUps / TrilogyMotion::UpsPerByte(npc)));
		r.sent_ms = ms;
		return r;
	}

	void ClientMovesAtPredictedSpeed()
	{
		for (float ms : { 8.0f, 16.0f, 33.0f }) {
			Client c;
			c.Take(RowAt(0, 0, 0, 44, 1), 0, true);
			float t = 0;
			while (t < 4000) {
				c.Step(ms);
				t += ms;
			}
			TEST_ASSERT(std::fabs(c.y / (t / 1000.0f) - 25.6f) < 0.1f);
		}
	}

	void RunnerIsToldFromWalker()
	{
		const auto running = [](float speed, int bonus) {
			const float v = speed * TrilogyMotion::kAccel / (1.0f - TrilogyMotion::kFriction) * 16.0f;
			return TrilogyMotion::IsRunning(static_cast<int8_t>(speed * 10.0f), 0, static_cast<int32_t>(v), bonus);
		};
		for (int bonus : { -40, 0, 30, 55, 65, 120 }) {
			const float spells = TrilogyMotion::kPlayerRunSpeed * bonus / 100.0f;
			TEST_ASSERT(running(TrilogyMotion::kPlayerRunSpeed + spells, bonus));
			TEST_ASSERT(!running(TrilogyMotion::kPlayerWalkSpeed + spells, bonus));
			TEST_ASSERT(!running(-TrilogyMotion::kPlayerWalkSpeed - spells, bonus));
		}
		// from the logs, both with Spirit of Wolf: a walk (byte 8), and just setting off
		TEST_ASSERT(!TrilogyMotion::IsRunning(8, 0, 29, 55));
		TEST_ASSERT(!TrilogyMotion::IsRunning(8, 10, 0, 55));
		TEST_ASSERT(!TrilogyMotion::IsRunning(0, 0, 0, 0));
	}

	void ServerSpeedsAreShowable()
	{
		TEST_ASSERT(TrilogyMotion::ClientSpeed(0) == 0);
		TEST_ASSERT(TrilogyMotion::ClientSpeed(46) == 44);
		for (int speed = 1; speed <= 225; ++speed) {
			const int   shown = TrilogyMotion::ClientSpeed(speed);
			const float bytes = shown * TrilogyMotion::kServerUps / TrilogyMotion::UpsPerByte(false);
			TEST_ASSERT(shown > 0 && TrilogyMotion::ClientSpeed(shown) == shown);
			// within what the 5 s refresh leaves unseen
			TEST_ASSERT(std::fabs(bytes - std::lround(bytes)) * TrilogyMotion::UpsPerByte(false) * 5.0f < TrilogyMotion::kDriftUnits);
		}
	}

	// The first frame after a row: with the velocity it goes on as before,
	// without it the spawn starts from a standstill.
	void RowKeepsTheStride()
	{
		const float steady = 25.6f * 0.016f;
		for (float heading : { 0.0f, 50.0f, 200.0f, 390.0f }) {
			for (bool with_delta : { true, false }) {
				Client c;
				const auto r = RowAt(100, 100, heading, 44, 1);
				c.Take(r, 0, with_delta);
				c.Step(16.0f);
				const float moved = std::hypot(c.x - r.x, c.y - r.y);
				TEST_ASSERT(with_delta ? std::fabs(moved - steady) < steady * 0.05f : moved < steady * 0.45f);
			}
		}
	}

	void StraightRunNeedsFewRows()
	{
		Client             c;
		TrilogyMotion::Row last;
		int                rows  = 0;
		float              worst = 0;
		const float        h     = 77.0f;
		const float        ups   = 44 * TrilogyMotion::kServerUps;
		for (uint64_t ms = 1; ms < 20000; ms += 16) {
			const float d = ups * ms / 1000.0f;
			const float x = d * std::sin(h * 3.14159265f / 256.0f), y = d * std::cos(h * 3.14159265f / 256.0f);
			auto        r = RowAt(x, y, h, 44, ms);
			if (TrilogyMotion::NeedsRow(last, r, x, y, false, ms)) {
				if (rows++) {
					worst = std::max(worst, std::hypot(r.x - c.x, r.y - c.y));
				}
				c.Take(r, 0, true);
				last = r;
			}
			c.Step(16.0f);
		}
		TEST_ASSERT(rows <= 5);
		TEST_ASSERT(worst < 2.8f);
	}

	void TurnIsShownAtOnce()
	{
		const auto last = RowAt(0, 0, 0, 44, 1000);
		const auto now  = [&](float heading, uint64_t ms) {
			const float y = 25.52f * (ms - 1000) / 1000.0f;
			return TrilogyMotion::NeedsRow(last, RowAt(0, y, heading, 44, ms), 0, y, false, ms);
		};
		TEST_ASSERT(!now(0, 1300));
		TEST_ASSERT(!now(2, 1300));  // one wire unit
		TEST_ASSERT(now(4, 1300));
		TEST_ASSERT(!now(4, 1150));
		TEST_ASSERT(now(508, 1300)); // across north
		TEST_ASSERT(now(128, 1100));
		TEST_ASSERT(!now(128, 1050));
	}

	// What a player's client sends for itself at this speed (0x4a3534).
	static float Reported(float speed)
	{
		const float v = speed * TrilogyMotion::kAccel / (1.0f - TrilogyMotion::kFriction) * 16.0f;
		return TrilogyMotion::ReportedUps(static_cast<int8_t>(speed * 10.0f - 0.001f), 0, static_cast<int32_t>(v));
	}

	void LeaderSpeedIsNotCut()
	{
		// a run, a run and a walk with Spirit of Wolf (+55%), a run with Selo's (+65%)
		for (float speed : { 0.70f, 1.085f, 0.845f, 1.155f }) {
			TEST_ASSERT(std::fabs(Reported(speed) - speed * 10.0f * TrilogyMotion::UpsPerByte(false)) < 1.3f);
		}
		// just setting off: the velocity is still low
		TEST_ASSERT(std::fabs(TrilogyMotion::ReportedUps(-8, 0, 10) - 8 * TrilogyMotion::UpsPerByte(false)) < 0.01f);
	}

	// The legs run at 1 + v / 2 (0x490082).  A bot in step with its leader: like
	// the leader's own, within what the wire can say.
	void LegsKeepThePlayersPace()
	{
		const float per_byte = TrilogyMotion::UpsPerByte(false) / TrilogyMotion::kDtPerSec / 2.0f;
		for (float speed : { 0.70f, 1.085f, 0.845f, 1.155f }) {
			const float player = 1.0f + speed * 10.0f * per_byte;
			const auto  row    = RowAt(0, 0, 0, TrilogyMotion::SpeedForUps(Reported(speed)), 1);
			TEST_ASSERT(std::fabs(1.0f + row.anim * per_byte - player) < player * 0.04f);
		}
	}

	// Running down a hill of 0.6, a row twice a second.  Feet on the ground at
	// the row's own spot and the velocity in it: it never stands still.  Feet
	// where a straight line had them, 2 units up, and no velocity: it hangs.
	void DownhillWalks()
	{
		int hangs[2] = { 0, 0 };
		for (int now = 0; now < 2; ++now) {
			Client c;
			c.ground = [](float, float y) { return -0.6f * y; };
			for (uint64_t ms = 0; ms < 8000; ms += 16) {
				const float y = 25.52f * ms / 1000.0f;
				if (ms % 512 == 0) {
					const auto r = RowAt(0, y, 0, 44, ms + 1);
					c.Take(r, now ? c.ground(0, r.y) : c.ground(0, y) + 2.0f, now);
				}
				const float before = c.y;
				c.Step(16.0f);
				if (c.y - before < 0.1f) {
					++hangs[now];
				}
			}
		}
		TEST_ASSERT(hangs[1] == 0);
		TEST_ASSERT(hangs[0] > 50);
	}

	// PlayerBots get a player's speeds: as fast as one on the client's screen,
	// little enough off to need no more rows, and with running legs (the client:
	// if the row's speed is above the spawn's walk speed).
	void PlayerBotsRunLikePlayers()
	{
		const float player = 29.87f; // 0.70, 0x4d6f06
		const int   run    = TrilogyMotion::ServerSpeed(TrilogyMotion::kPlayerRunSpeed);
		TEST_ASSERT(std::fabs(run * TrilogyMotion::kServerUps - player) * 5.0f < TrilogyMotion::kDriftUnits);
		for (int spell : { 0, 30, 55, 65 }) {
			const auto  row  = RowAt(0, 0, 0, run + run * spell / 100, 1);
			const float real = player * (1.0f + spell / 100.0f);
			TEST_ASSERT(row.anim * TrilogyMotion::kByteToSpeed > TrilogyMotion::kPlayerWalkSpeed);
			TEST_ASSERT(std::fabs(row.anim * TrilogyMotion::UpsPerByte(false) - real) <= TrilogyMotion::UpsPerByte(false) / 2.0f + 0.5f);
		}
		// as they were: byte 4, slower than a player's walk
		TEST_ASSERT(RowAt(0, 0, 0, 28, 1).anim * TrilogyMotion::kByteToSpeed < TrilogyMotion::kPlayerWalkSpeed);
	}

	// An NPC goes on after a row as before it, at the predicted speed, up to a
	// byte over 127 (read unsigned).
	void NpcKeepsItsStride()
	{
		for (int speed : { 18, 50, 120, 520 }) {
			for (float heading : { 0.0f, 50.0f, 200.0f, 390.0f }) {
				Client c;
				c.npc        = true;
				const auto r = RowAt(100, 100, heading, speed, 1, true);
				c.Take(r, 0, true);
				const float steady = static_cast<uint8_t>(r.anim) * TrilogyMotion::UpsPerByte(true) * 0.016f;
				for (int i = 0; i < 60; ++i) {
					const float x = c.x, y = c.y;
					c.Step(16.0f);
					TEST_ASSERT(std::fabs(std::hypot(c.x - x, c.y - y) - steady) < steady * 0.05f);
				}
			}
		}
	}

	// Feet on the ground at the row's own spot: an NPC never stands still on a
	// slope.  Feet up on the straight line between two path points: it does.
	void NpcWalksOverHills()
	{
		for (int speed : { 18, 50 }) {
			int hangs[2] = { 0, 0 };
			for (int now = 0; now < 2; ++now) {
				Client c;
				c.npc           = true;
				c.ground        = [](float, float y) { return 20.0f * std::sin(y / 60.0f); };
				const float ups = speed * TrilogyMotion::kServerUps;
				for (uint64_t ms = 0; ms < 20000; ms += 16) {
					const float y = ups * ms / 1000.0f;
					if (ms % 512 == 0) {
						const auto r = RowAt(0, y, 0, speed, ms + 1, true);
						c.Take(r, now ? c.ground(0, r.y) : c.ground(0, y) + 2.0f, now);
					}
					const float before = c.y;
					c.Step(16.0f);
					hangs[now] += c.y - before < ups * 0.016f * 0.5f;
				}
			}
			TEST_ASSERT(hangs[1] == 0);
			TEST_ASSERT(hangs[0] > 50);
		}
	}
};

#endif
