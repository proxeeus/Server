/*	EQEMu: Everquest Server Emulator
	Copyright (C) 2001-2026 EQEMu Development Team (http://eqemulator.net)

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; version 2 of the License.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY except by those people which sell it, which
	are required to give you total support for your newly bought product;
	without even the implied warranty of MERCHANTABILITY or FITNESS FOR
	A PARTICULAR PURPOSE. See the GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
*/

#ifndef __EQEMU_TESTS_TRILOGY_INSPECT_H
#define __EQEMU_TESTS_TRILOGY_INSPECT_H

#include "cppunit/cpptest.h"
#include "../zone/trilogy_inspect.h"

#include <string>

// zone/trilogy_inspect.h: the offsets checked here are the ones eqgame.exe
// 0x496743 jt[38] writes and the inspect window reads.
class TrilogyInspectTest : public Test::Suite {
	typedef void (TrilogyInspectTest::*TestFunction)(void);

public:
	TrilogyInspectTest()
	{
		TEST_ADD(TrilogyInspectTest::EmptyAnswer);
		TEST_ADD(TrilogyInspectTest::ItemsLandInClientSlots);
		TEST_ADD(TrilogyInspectTest::IconsTheClientLacks);
		TEST_ADD(TrilogyInspectTest::LongStringsStayInTheirField);
		TEST_ADD(TrilogyInspectTest::SanitizesARelayedAnswer);
	}

private:
	using Answer = TrilogyInspect::Answer;

	static const char* Raw(const Answer& a, size_t offset)
	{
		return reinterpret_cast<const char*>(&a) + offset;
	}
	static int Icon(const Answer& a, int slot)
	{
		int16 icon;
		std::memcpy(&icon, Raw(a, 0x2c8 + slot * 2), sizeof(icon));
		return icon;
	}

	void EmptyAnswer()
	{
		Answer a;
		std::memset(&a, 0x55, sizeof(a));
		TrilogyInspect::Clear(a);
		TEST_ASSERT(sizeof(a) == 0x414);
		for (int i = 0; i < 22; ++i) {
			TEST_ASSERT(Raw(a, 8 + i * 32)[0] == '\0');
			TEST_ASSERT(Icon(a, i) == -1);
		}
		TEST_ASSERT(Raw(a, 0x2f4)[0] == '\0');
		TEST_ASSERT(Raw(a, 0x3f4)[0] == '\0');
	}

	void ItemsLandInClientSlots()
	{
		TEST_ASSERT(TrilogyInspect::EmuSlot(0) == -1);
		TEST_ASSERT(TrilogyInspect::EmuSlot(1) == 1);
		TEST_ASSERT(TrilogyInspect::EmuSlot(20) == 20);
		TEST_ASSERT(TrilogyInspect::EmuSlot(21) == 22); // ammo, not the power source
		TEST_ASSERT(TrilogyInspect::EmuSlot(22) == -1);

		Answer a;
		TrilogyInspect::Clear(a);
		TrilogyInspect::SetItem(a, 0, "On the cursor", 600);
		TrilogyInspect::SetItem(a, 1, "Earring", 1246);
		TrilogyInspect::SetItem(a, 21, "Arrow", 500);
		TrilogyInspect::SetItem(a, 22, "Nowhere", 600);
		TEST_ASSERT(Raw(a, 8)[0] == '\0');
		TEST_ASSERT(Icon(a, 0) == -1);
		TEST_ASSERT(std::string(Raw(a, 8 + 32)) == "Earring");
		TEST_ASSERT(Icon(a, 1) == 1246);
		TEST_ASSERT(std::string(Raw(a, 8 + 21 * 32)) == "Arrow");
		TEST_ASSERT(Icon(a, 21) == 500);
		TEST_ASSERT(Raw(a, 0x2f4)[0] == '\0');
	}

	void IconsTheClientLacks()
	{
		TEST_ASSERT(TrilogyInspect::WireIcon(0) == 500);
		TEST_ASSERT(TrilogyInspect::WireIcon(499) == 500);
		TEST_ASSERT(TrilogyInspect::WireIcon(1267) == 1267);
		TEST_ASSERT(TrilogyInspect::WireIcon(1268) == 500);
		TEST_ASSERT(TrilogyInspect::WireIcon(3133) == 500);
		TEST_ASSERT(TrilogyInspect::WireIcon(65536 + 600) == 500);
	}

	void LongStringsStayInTheirField()
	{
		Answer a;
		TrilogyInspect::Clear(a);
		TrilogyInspect::SetItem(a, 5, std::string(64, 'n').c_str(), 600);
		TrilogyInspect::SetText(a, std::string(400, 't').c_str());
		TEST_ASSERT(std::string(Raw(a, 8 + 5 * 32)) == std::string(31, 'n'));
		TEST_ASSERT(Raw(a, 8 + 6 * 32)[0] == '\0');
		TEST_ASSERT(std::string(Raw(a, 0x2f4)) == std::string(255, 't'));
		TEST_ASSERT(Raw(a, 0x3f4)[0] == '\0'); // the title line
	}

	void SanitizesARelayedAnswer()
	{
		Answer a;
		std::memset(&a, 'x', sizeof(a));
		a.item_icons[2] = -1;
		a.item_icons[3] = 700;
		a.item_icons[4] = 3000;
		TrilogyInspect::Sanitize(a);
		TEST_ASSERT(Raw(a, 8)[0] == '\0');
		TEST_ASSERT(Icon(a, 0) == -1);
		TEST_ASSERT(std::string(Raw(a, 8 + 32)) == std::string(31, 'x'));
		TEST_ASSERT(Icon(a, 2) == -1);
		TEST_ASSERT(Icon(a, 3) == 700);
		TEST_ASSERT(Icon(a, 4) == 500);
		TEST_ASSERT(std::string(Raw(a, 0x2f4)) == std::string(255, 'x'));
		TEST_ASSERT(std::string(Raw(a, 0x3f4)) == std::string(31, 'x'));
		TEST_ASSERT(a.requester_id == 0x78787878u && a.target_id == 0x78787878u);
	}
};

#endif
