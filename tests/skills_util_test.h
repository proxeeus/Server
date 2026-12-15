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
#include "../common/classes.h"
#include "../common/skills.h"
#include "../common/spdat.h"

class SkillsUtilsTest: public Test::Suite {
	typedef void(SkillsUtilsTest::*TestFunction)(void);
public:
	SkillsUtilsTest() {
		TEST_ADD(SkillsUtilsTest::IsTradeskill);
		TEST_ADD(SkillsUtilsTest::IsSpecializedSkill);
		TEST_ADD(SkillsUtilsTest::GetRacialSkill);
		TEST_ADD(SkillsUtilsTest::GetSkillGainLimit);
		TEST_ADD(SkillsUtilsTest::GetSpecialAttackDamage);
		TEST_ADD(SkillsUtilsTest::GetSpellLevelBonus);
		TEST_ADD(SkillsUtilsTest::GetResistantDisciplineValue);
		TEST_ADD(SkillsUtilsTest::GetDisciplineReuseTime);
		TEST_ADD(SkillsUtilsTest::GetEraMana);
		TEST_ADD(SkillsUtilsTest::GetHandToHandDelay);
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

	void GetSpecialAttackDamage() {
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillKick, 5) == 3);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillKick, 149) == 6);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillKick, 210) == 7);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillBash, 240) == 6);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillRoundKick, 225) == 9);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillFlyingKick, 155) == 28);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillFlyingKick, 225) == 29);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillDragonPunch, 225) == 16);
		TEST_ASSERT(EQ::skills::GetSpecialAttackDamage(EQ::skills::SkillBackstab, 225) == 0);
	}

	void GetSpellLevelBonus() {
		TEST_ASSERT(::GetSpellLevelBonus(SPELL_HARM_TOUCH, 40) == 0);
		TEST_ASSERT(::GetSpellLevelBonus(SPELL_HARM_TOUCH, 50) == -200);
		TEST_ASSERT(::GetSpellLevelBonus(SPELL_HARM_TOUCH, 65) == -400);
		TEST_ASSERT(::GetSpellLevelBonus(SPELL_LAY_ON_HANDS, 1) == 0);
		TEST_ASSERT(::GetSpellLevelBonus(SPELL_LAY_ON_HANDS, 60) == 880);
		TEST_ASSERT(::GetSpellLevelBonus(742, 43) == 0); // Denon's Desperate Dirge
		TEST_ASSERT(::GetSpellLevelBonus(742, 60) == -150);
		TEST_ASSERT(::GetSpellLevelBonus(13, 60) == 0);
	}

	void GetResistantDisciplineValue() {
		TEST_ASSERT(::GetResistantDisciplineValue(Class::Warrior, 30) == 20);
		TEST_ASSERT(::GetResistantDisciplineValue(Class::Monk, 30) == 3);
		TEST_ASSERT(::GetResistantDisciplineValue(Class::Rogue, 50) == 10);
		TEST_ASSERT(::GetResistantDisciplineValue(Class::Monk, 60) == 10);
		TEST_ASSERT(::GetResistantDisciplineValue(Class::Paladin, 51) == 10);
	}

	void GetEraMana() {
		TEST_ASSERT(GetEraBaseMana(Class::Cleric, 60, 200) == 2475);
		TEST_ASSERT(GetEraBaseMana(Class::Cleric, 60, 255) == 2475); // nothing above 200
		TEST_ASSERT(GetEraBaseMana(Class::Wizard, 60, 150) == 1912);
		TEST_ASSERT(GetEraBaseMana(Class::Druid, 10, 100) == 225);
		TEST_ASSERT(GetEraBaseMana(Class::ShadowKnight, 60, 200) == 2475);
		TEST_ASSERT(GetEraBaseMana(Class::Paladin, 8, 100) == 0);
		TEST_ASSERT(GetEraBaseMana(Class::Ranger, 9, 100) == 202);
		TEST_ASSERT(GetEraBaseMana(Class::Bard, 1, 100) == 22);
		TEST_ASSERT(GetEraBaseMana(Class::Warrior, 60, 200) == 0);
		TEST_ASSERT(GetEraBaseMana(Class::Monk, 60, 200) == 0);
		TEST_ASSERT(GetEraBaseMana(Class::Rogue, 60, 200) == 0);

		TEST_ASSERT(GetEraMaxMana(2475, 1000) == 3475);
		TEST_ASSERT(GetEraMaxMana(2475, 1500) == 2475 + 1237); // half of the base
		TEST_ASSERT(GetEraMaxMana(2475, -100) == 2375);
		TEST_ASSERT(GetEraMaxMana(0, 100) == 0);
	}

	void GetHandToHandDelay() {
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Warrior, false, 60) == 35);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Monk, false, 1) == 35);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Monk, false, 28) == 34);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Monk, false, 50) == 29);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Monk, false, 60) == 26);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Monk, true, 30) == 34);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Monk, true, 60) == 29);
		TEST_ASSERT(GetHandToHandDelayForLevel(Class::Beastlord, false, 60) == 28);
	}

	void GetDisciplineReuseTime() {
		TEST_ASSERT(::GetDisciplineReuseTime(15 * 60, 52, 52) == 15 * 60); // Evasive
		TEST_ASSERT(::GetDisciplineReuseTime(15 * 60, 60, 52) == 7 * 60);
		TEST_ASSERT(::GetDisciplineReuseTime(72 * 60, 60, 55) == 67 * 60); // Holyforge
		TEST_ASSERT(::GetDisciplineReuseTime(12 * 60, 60, 51) == 4 * 60);  // Stonestance
		TEST_ASSERT(::GetDisciplineReuseTime(9 * 60, 60, 52) == 4 * 60);   // Thunderkick
	}
};

#endif
