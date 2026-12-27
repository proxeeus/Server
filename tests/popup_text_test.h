#ifndef __EQEMU_TESTS_POPUP_TEXT_H
#define __EQEMU_TESTS_POPUP_TEXT_H

#include "cppunit/cpptest.h"
#include "../zone/popup_text.h"

class PopupTextTest : public Test::Suite {
	typedef void(PopupTextTest::*TestFunction)(void);
public:
	PopupTextTest() {
		TEST_ADD(PopupTextTest::TableBecomesLines);
		TEST_ADD(PopupTextTest::BreaksAndColours);
		TEST_ADD(PopupTextTest::PlainTextIsKept);
	}
	~PopupTextTest() {}

private:
	void TableBecomesLines()
	{
		const auto l = PopupText::Lines(
			"<table><tr><td>ID</td><td>Name</td></tr><tr><td>0</td><td>1H Blunt</td></tr></table>");
		TEST_ASSERT(l.size() == 2);
		TEST_ASSERT(l[0] == "ID | Name");
		TEST_ASSERT(l[1] == "0 | 1H Blunt");
	}
	void BreaksAndColours()
	{
		const auto l = PopupText::Lines("<c \"#F62217\">WARNING<BR>Second&nbsp;&amp; last</c><br><br/>");
		TEST_ASSERT(l.size() == 2);
		TEST_ASSERT(l[0] == "WARNING");
		TEST_ASSERT(l[1] == "Second & last");
	}
	void PlainTextIsKept()
	{
		const auto l = PopupText::Lines("5 < 6 & 100% <unclosed");
		TEST_ASSERT(l.size() == 1);
		TEST_ASSERT(l[0] == "5 < 6 & 100% <unclosed");
		TEST_ASSERT(PopupText::Lines("").empty());
		TEST_ASSERT(PopupText::Lines("<table><tr><td></td></tr></table>").empty());
	}
};

#endif
