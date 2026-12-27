#ifndef EQEMU_ZONE_SPAWN_EVENT_CATCH_UP_H
#define EQEMU_ZONE_SPAWN_EVENT_CATCH_UP_H

#include "../common/eqtime.h"

#include <vector>

// Spawn events (day and night, mostly) that came due while the zone was down.
// A template, so the unit test can check it (tests/spawn_event_catch_up_test.h).
namespace SpawnEventCatchUp {

template <typename Event>
struct Entry {
	Event *event;
	bool  execute;     // false: only move the trigger time (strict and too late)
	bool  ran = false; // at least one trigger time has passed
};

// Goes through all missed trigger times, the oldest first, until each event's next
// one is ahead of now. The order matters: several events can set the same condition,
// and the latest one has to win. At the same minute, they run in the order given.
template <typename Event, typename Execute>
void Run(std::vector<Entry<Event>> &entries, TimeOfDay_Struct now, Execute execute)
{
	while (true) {
		Entry<Event> *oldest = nullptr;
		for (auto &e : entries) {
			if (
				EQTime::IsTimeBefore(&now, &e.event->next) &&
				(!oldest || EQTime::IsTimeBefore(&oldest->event->next, &e.event->next))
			) {
				oldest = &e;
			}
		}

		if (!oldest) {
			return;
		}

		if (oldest->execute) {
			execute(*oldest->event);
		}

		//add the period of the event to the trigger time
		EQTime::AddMinutes(oldest->event->period, &oldest->event->next);
		oldest->ran = true;
	}
}

}

#endif
