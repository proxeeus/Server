#ifndef __EQEMU_TESTS_GUILD_WAR_H
#define __EQEMU_TESTS_GUILD_WAR_H

#include "cppunit/cpptest.h"
#include "../zone/guild_war.h"

class GuildWarTest : public Test::Suite {
	typedef void(GuildWarTest::*TestFunction)(void);
public:
	GuildWarTest() {
		TEST_ADD(GuildWarTest::KeysReadBack);
		TEST_ADD(GuildWarTest::WarWorksBothWaysAndEnds);
		TEST_ADD(GuildWarTest::DaysStayInTheClientsLimits);
		TEST_ADD(GuildWarTest::ChangesAreFound);
	}
	~GuildWarTest() {}

private:
	void KeysReadBack()
	{
		GuildWar::Pair p;
		TEST_ASSERT(GuildWar::Key(GuildWar::PairOf(12, 3)) == "guild_war_3_12");
		TEST_ASSERT(GuildWar::ParseKey("guild_war_3_12", p) && p.first == 3 && p.second == 12);
		TEST_ASSERT(!GuildWar::ParseKey("guild_war_3_12x", p));
		TEST_ASSERT(!GuildWar::ParseKey("guild_war_12_3", p));
		TEST_ASSERT(!GuildWar::ParseKey("guild_war_3", p));
	}
	void WarWorksBothWaysAndEnds()
	{
		GuildWar::List wars;
		wars[{ 3, 12 }].expires = 1000;
		TEST_ASSERT(GuildWar::IsActive(wars, 3, 12, 999));
		TEST_ASSERT(GuildWar::IsActive(wars, 12, 3, 999));
		TEST_ASSERT(!GuildWar::IsActive(wars, 12, 3, 1000));
		TEST_ASSERT(!GuildWar::IsActive(wars, 3, 3, 999));
		TEST_ASSERT(!GuildWar::IsActive(wars, 3, 0xFFFFFFFF, 999));
	}
	void DaysStayInTheClientsLimits()
	{
		TEST_ASSERT(GuildWar::ClampDays(-4) == 1);
		TEST_ASSERT(GuildWar::ClampDays(7) == 7);
		TEST_ASSERT(GuildWar::ClampDays(5000) == 14);
		TEST_ASSERT(GuildWar::DaysLeft(86400 * 14, 0) == 14);
		TEST_ASSERT(GuildWar::DaysLeft(86400 * 14, 1) == 14);
		TEST_ASSERT(GuildWar::DaysLeft(10, 0) == 1);
		TEST_ASSERT(GuildWar::DaysLeft(10, 10) == 0);
	}
	void ChangesAreFound()
	{
		GuildWar::List before, after;
		before[{ 1, 2 }].first = "Old";
		before[{ 1, 3 }];
		after[{ 1, 3 }];
		after[{ 4, 5 }].second = "New";
		const auto c = GuildWar::Diff(before, after);
		TEST_ASSERT(c.size() == 2);
		TEST_ASSERT(!c[0].started && c[0].war.first == "Old");
		TEST_ASSERT(c[1].started && c[1].war.second == "New");
	}
};

#endif
