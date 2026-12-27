#ifndef __EQEMU_TESTS_SOULMARKS_H
#define __EQEMU_TESTS_SOULMARKS_H

#include "cppunit/cpptest.h"
#include "../zone/soulmarks.h"

class SoulmarksTest : public Test::Suite {
	typedef void(SoulmarksTest::*TestFunction)(void);
public:
	SoulmarksTest() {
		TEST_ADD(SoulmarksTest::StoredAndReadBack);
		TEST_ADD(SoulmarksTest::WindowChangesTypesOnly);
		TEST_ADD(SoulmarksTest::BadLinesAreSkipped);
	}
	~SoulmarksTest() {}

private:
	static Soulmarks::Entry_Struct Make(int type, int time, const std::string& text)
	{
		Soulmarks::Entry_Struct e{};
		e.type = type;
		e.time = time;
		Soulmarks::Put(e.name, "Wabumkin");
		Soulmarks::Put(e.gm_name, "Aradune");
		Soulmarks::Put(e.text, text);
		return e;
	}
	void StoredAndReadBack()
	{
		const auto l = Soulmarks::Load(Soulmarks::Store({
			Make(Soulmarks::Praise, 5, "Helped a\tnew\nplayer"), Make(Soulmarks::Warning, 6, std::string(400, 'x')) }));
		TEST_ASSERT(l.size() == 2);
		TEST_ASSERT(Soulmarks::Text(l[0].text) == "Helped a new player");
		TEST_ASSERT(Soulmarks::Text(l[0].name) == "Wabumkin" && Soulmarks::Text(l[0].id).empty());
		TEST_ASSERT(l[1].time == 6 && l[1].type == Soulmarks::Warning);
		TEST_ASSERT(Soulmarks::Text(l[1].text).size() == 255);
	}
	void WindowChangesTypesOnly()
	{
		const Soulmarks::List   stored = { Make(1, 5, "a"), Make(2, 6, "b"), Make(2, 7, "c") };
		Soulmarks::Window_Struct w{};
		w.entries[0] = Make(0, 5, "a");      // deleted
		w.entries[1] = Make(3, 6, "forged"); // now a note
		w.entries[2] = Make(0, 99, "c");     // not the same soulmark
		const auto l = Soulmarks::Edit(stored, w.entries);
		TEST_ASSERT(l.size() == 2);
		TEST_ASSERT(l[0].type == Soulmarks::Note && Soulmarks::Text(l[0].text) == "b");
		TEST_ASSERT(l[1].type == Soulmarks::Warning && l[1].time == 7);
	}
	void BadLinesAreSkipped()
	{
		TEST_ASSERT(Soulmarks::Load("").empty());
		TEST_ASSERT(Soulmarks::Load("junk\n9\t1\ta\tb\tc\td\te\n1\t2\t3").empty());
	}
};

#endif
