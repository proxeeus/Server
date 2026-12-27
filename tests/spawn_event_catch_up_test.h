#ifndef __EQEMU_TESTS_SPAWN_EVENT_CATCH_UP_H
#define __EQEMU_TESTS_SPAWN_EVENT_CATCH_UP_H

#include "cppunit/cpptest.h"
#include "../zone/spawn_event_catch_up.h"

#include <map>
#include <vector>

// zone/spawn_event_catch_up.h, with the four events every day and night zone has:
// condition 1 is on by day, condition 2 by night.
class SpawnEventCatchUpTest : public Test::Suite {
	typedef void (SpawnEventCatchUpTest::*TestFunction)(void);

public:
	SpawnEventCatchUpTest()
	{
		TEST_ADD(SpawnEventCatchUpTest::DayBoot);
		TEST_ADD(SpawnEventCatchUpTest::NightBoot);
		TEST_ADD(SpawnEventCatchUpTest::EveryHourAndGap);
		TEST_ADD(SpawnEventCatchUpTest::NothingMissed);
		TEST_ADD(SpawnEventCatchUpTest::StrictOnlyMovesOn);
		TEST_ADD(SpawnEventCatchUpTest::SameMinuteKeepsTheOrder);
	}

private:
	struct Event {
		int              id;
		int              condition;
		int              value;
		uint32           period;
		TimeOfDay_Struct next;
	};

	static TimeOfDay_Struct At(uint8 hour, uint8 minute, uint8 day)
	{
		TimeOfDay_Struct t{};
		t.hour   = hour;
		t.minute = minute;
		t.day    = day;
		t.month  = 2;
		t.year   = 3239;
		return t;
	}

	// The events as a zone saved them when it went down at down_hour on the 10th
	static std::vector<Event> FourEvents(uint8 down_hour)
	{
		const auto morning = At(7, 0, down_hour < 7 ? 10 : 11);
		const auto evening = At(21, 0, down_hour < 21 ? 10 : 11);
		return {
			{ 1, 1, 0, 1440, evening },
			{ 2, 1, 1, 1440, morning },
			{ 3, 2, 0, 1440, morning },
			{ 4, 2, 1, 1440, evening },
		};
	}

	static bool IsDay(uint8 hour) { return hour >= 7 && hour < 21; }

	static std::map<int, int> CatchUp(std::vector<Event> &events, uint8 down_hour, TimeOfDay_Struct now)
	{
		std::map<int, int> conditions = { { 1, IsDay(down_hour) }, { 2, !IsDay(down_hour) } };
		std::vector<SpawnEventCatchUp::Entry<Event>> entries;
		for (auto &e : events) {
			entries.push_back({ &e, true });
		}
		SpawnEventCatchUp::Run(entries, now, [&](Event &e) { conditions[e.condition] = e.value; });
		return conditions;
	}

	// Down by day, up the next day: missed 21:00 and 7:00
	void DayBoot()
	{
		auto events     = FourEvents(12);
		auto conditions = CatchUp(events, 12, At(12, 0, 11));
		TEST_ASSERT(conditions[1] == 1 && conditions[2] == 0);
		TEST_ASSERT(events[0].next.hour == 21 && events[0].next.day == 11);
		TEST_ASSERT(events[1].next.hour == 7 && events[1].next.day == 12);
	}

	// Down by night, up the next night: missed 7:00 and 21:00
	void NightBoot()
	{
		auto events     = FourEvents(23);
		auto conditions = CatchUp(events, 23, At(23, 0, 11));
		TEST_ASSERT(conditions[1] == 0 && conditions[2] == 1);
		TEST_ASSERT(events[0].next.hour == 21 && events[0].next.day == 12);
		TEST_ASSERT(events[1].next.hour == 7 && events[1].next.day == 12);
	}

	void EveryHourAndGap()
	{
		bool right = true;
		for (int down = 1; down <= 24; down++) {
			for (int day = 11; day <= 14; day++) {
				for (int hour = 1; hour <= 24; hour++) {
					auto events     = FourEvents(down);
					auto now        = At(hour, 30, day);
					auto conditions = CatchUp(events, down, now);
					right &= conditions[1] == IsDay(hour) && conditions[2] == !IsDay(hour);
					for (auto &e : events) {
						right &= !EQTime::IsTimeBefore(&now, &e.next);
					}
				}
			}
		}
		TEST_ASSERT(right);
	}

	void NothingMissed()
	{
		auto event = Event{ 1, 1, 0, 1440, At(21, 0, 10) };
		std::vector<SpawnEventCatchUp::Entry<Event>> entries = { { &event, true } };
		int runs = 0;
		SpawnEventCatchUp::Run(entries, At(21, 0, 10), [&](Event &) { runs++; });
		TEST_ASSERT(runs == 0 && !entries[0].ran && event.next.day == 10);
	}

	void StrictOnlyMovesOn()
	{
		auto event = Event{ 1, 1, 0, 1440, At(21, 0, 10) };
		std::vector<SpawnEventCatchUp::Entry<Event>> entries = { { &event, false } };
		int runs = 0;
		SpawnEventCatchUp::Run(entries, At(12, 0, 13), [&](Event &) { runs++; });
		TEST_ASSERT(runs == 0 && entries[0].ran && event.next.hour == 21 && event.next.day == 13);
	}

	void SameMinuteKeepsTheOrder()
	{
		std::vector<Event> events = { { 1, 1, 5, 1440, At(7, 0, 10) }, { 2, 1, 6, 1440, At(7, 0, 10) } };
		auto conditions = CatchUp(events, 6, At(12, 0, 10));
		TEST_ASSERT(conditions[1] == 6);
	}
};

#endif
