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

#ifndef __EQEMU_TESTS_TRILOGY_APPEARANCE_H
#define __EQEMU_TESTS_TRILOGY_APPEARANCE_H

#include "cppunit/cpptest.h"
#include "../zone/trilogy_appearance.h"
#include "../common/races.h"

class TrilogyAppearanceTest : public Test::Suite {
	typedef void (TrilogyAppearanceTest::*TestFunction)(void);

public:
	TrilogyAppearanceTest()
	{
		TEST_ADD(TrilogyAppearanceTest::PlayerRacesMatchTheClient);
		TEST_ADD(TrilogyAppearanceTest::CustomSizesAreSentAgain);
		TEST_ADD(TrilogyAppearanceTest::DefaultSizesAreNot);
		TEST_ADD(TrilogyAppearanceTest::WireSizeRounds);
		TEST_ADD(TrilogyAppearanceTest::WornArmor);
		TEST_ADD(TrilogyAppearanceTest::Helm);
		TEST_ADD(TrilogyAppearanceTest::Face);
	}

private:
	// A bot or player that drops an illusion gets the server's race height; the
	// client falls back to its own.  They have to be the same.
	void PlayerRacesMatchTheClient()
	{
		for (int race : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 128, 130}) {
			for (int gender : {0, 1}) {
				TEST_ASSERT(GetRaceGenderDefaultHeight(race, gender) ==
				            TrilogyAppearance::ClientDefaultSize(static_cast<uint16_t>(race)));
			}
		}
	}

	void CustomSizesAreSentAgain()
	{
		TEST_ASSERT(TrilogyAppearance::NeedsSizeAfterIllusion(6, 8.0f));   // Champion of Innoruuk
		TEST_ASSERT(TrilogyAppearance::NeedsSizeAfterIllusion(9, 3.0f));   // Gribnor the Small
		TEST_ASSERT(TrilogyAppearance::NeedsSizeAfterIllusion(183, 4.0f)); // Coldain
		TEST_ASSERT(TrilogyAppearance::NeedsSizeAfterIllusion(60, 4.0f));  // skeleton
	}

	void DefaultSizesAreNot()
	{
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(9, 8.0f));
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(7, 5.5f));  // can't be sent exactly
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(11, 3.5f));
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(43, 4.7f)); // bear
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(10, 8.8f)); // 9 either way
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(1, 0.0f));
		TEST_ASSERT(!TrilogyAppearance::NeedsSizeAfterIllusion(1, -1.0f));
	}

	void WireSizeRounds()
	{
		TEST_ASSERT(TrilogyAppearance::WireSize(4.7f) == 5);
		TEST_ASSERT(TrilogyAppearance::WireSize(8.0f) == 8);
		TEST_ASSERT(TrilogyAppearance::WireSize(0.2f) == 1);
	}

	void WornArmor()
	{
		TEST_ASSERT(TrilogyAppearance::ShowsWornArmor(true, 0));
		TEST_ASSERT(TrilogyAppearance::ShowsWornArmor(true, 0xFF));
		TEST_ASSERT(!TrilogyAppearance::ShowsWornArmor(true, 2));
		TEST_ASSERT(!TrilogyAppearance::ShowsWornArmor(false, 0));  // bear
		TEST_ASSERT(!TrilogyAppearance::ShowsWornArmor(false, 1));  // lich
	}

	void Helm()
	{
		TEST_ASSERT(TrilogyAppearance::IllusionHelm(3, 0xFF) == 3);
		TEST_ASSERT(TrilogyAppearance::IllusionHelm(3, 0) == 3);
		TEST_ASSERT(TrilogyAppearance::IllusionHelm(0, 2) == 2);
		TEST_ASSERT(TrilogyAppearance::IllusionHelm(0, 0xFF) == 0);
	}

	void Face()
	{
		TEST_ASSERT(TrilogyAppearance::WireFace(true, 7) == 7);
		TEST_ASSERT(TrilogyAppearance::WireFace(true, 76) == 6);    // tattooed barbarian
		TEST_ASSERT(TrilogyAppearance::WireFace(false, 3) == 3);    // Coldain
		TEST_ASSERT(TrilogyAppearance::WireFace(false, 0xFF) == 0);
		TEST_ASSERT(TrilogyAppearance::WireFace(true, 0xFF) == 0);
	}
};

#endif
