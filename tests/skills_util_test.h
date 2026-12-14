/*	EQEMu: Everquest Server Emulator
	Copyright (C) 2001-2014 EQEMu Development Team (http://eqemulator.net)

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

#ifndef __EQEMU_TESTS_SKILLS_UTILS_H
#define __EQEMU_TESTS_SKILLS_UTILS_H

#include "cppunit/cpptest.h"
#include "../common/races.h"
#include "../common/skills.h"

class SkillsUtilsTest: public Test::Suite {
	typedef void(SkillsUtilsTest::*TestFunction)(void);
public:
	SkillsUtilsTest() {
		TEST_ADD(SkillsUtilsTest::IsTradeskill);
		TEST_ADD(SkillsUtilsTest::IsSpecializedSkill);
		TEST_ADD(SkillsUtilsTest::GetRacialSkill);
		TEST_ADD(SkillsUtilsTest::GetSkillGainLimit);
	}

	~SkillsUtilsTest() {
	}

	private:
	void IsTradeskill() {
		TEST_ASSERT(EQ::skills::IsTradeskill(EQ::skills::SkillPottery));
		TEST_ASSERT(!EQ::skills::IsTradeskill(EQ::skills::SkillParry));
	}

	void IsSpecializedSkill() {
		TEST_ASSERT(EQ::skills::IsSpecializedSkill(EQ::skills::SkillSpecializeConjuration));
		TEST_ASSERT(!EQ::skills::IsSpecializedSkill(EQ::skills::SkillConjuration))
	}

	void GetRacialSkill() {
		TEST_ASSERT(EQ::skills::GetRacialSkill(Race::DarkElf, EQ::skills::SkillHide) == 50);
		TEST_ASSERT(EQ::skills::GetRacialSkill(Race::WoodElf, EQ::skills::SkillForage) == 50);
		TEST_ASSERT(EQ::skills::GetRacialSkill(Race::Iksar, EQ::skills::SkillSwimming) == 100);
		TEST_ASSERT(EQ::skills::GetRacialSkill(Race::DarkElf, EQ::skills::SkillSneak) == 0);
		TEST_ASSERT(EQ::skills::GetRacialSkill(Race::Human, EQ::skills::SkillHide) == 0);
	}

	void GetSkillGainLimit() {
		// Shaman Alchemy (from level 25) and caster Research (from level 16)
		TEST_ASSERT(EQ::skills::GetSkillGainLimit(EQ::skills::SkillAlchemy, 24, 25) == 0);
		TEST_ASSERT(EQ::skills::GetSkillGainLimit(EQ::skills::SkillAlchemy, 25, 25) == 5);
		TEST_ASSERT(EQ::skills::GetSkillGainLimit(EQ::skills::SkillAlchemy, 50, 25) == 130);
		TEST_ASSERT(EQ::skills::GetSkillGainLimit(EQ::skills::SkillResearch, 50, 16) == 175);
		TEST_ASSERT(EQ::skills::GetSkillGainLimit(EQ::skills::SkillBaking, 1, 1) > 250);
	}
};

#endif
