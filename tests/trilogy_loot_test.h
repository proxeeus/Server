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


#ifndef __EQEMU_TESTS_TRILOGY_LOOT_H
#define __EQEMU_TESTS_TRILOGY_LOOT_H

#include "cppunit/cpptest.h"
#include "../zone/trilogy_loot.h"

// zone/trilogy_loot.h: the slot numbers of an open corpse.
class TrilogyLootTest : public Test::Suite {
	typedef void (TrilogyLootTest::*TestFunction)(void);

public:
	TrilogyLootTest()
	{
		TEST_ADD(TrilogyLootTest::EveryItemIsAnItem);
		TEST_ADD(TrilogyLootTest::FullCorpse);
		TEST_ADD(TrilogyLootTest::UnknownSlots);
	}

private:
	// 30 items: each gets a number the client files as an item, not as bag
	// contents, and the number leads back to the same corpse slot.
	void EveryItemIsAnItem()
	{
		TrilogyLoot::SlotMap m;
		for (int16_t i = 0; i < TrilogyLoot::kSlots; ++i) {
			const int16_t emu  = static_cast<int16_t>(23 + i * 2);
			const int16_t wire = m.Assign(emu);
			TEST_ASSERT(wire >= 0 && wire < 0x1e);
			TEST_ASSERT(m.EmuSlot(wire) == emu);
			TEST_ASSERT(m.WireSlot(emu) == wire);
		}
	}

	void FullCorpse()
	{
		TrilogyLoot::SlotMap m;
		for (int16_t i = 0; i < TrilogyLoot::kSlots; ++i) m.Assign(static_cast<int16_t>(23 + i));
		TEST_ASSERT(m.Assign(99) == TrilogyLoot::kNone);
		TEST_ASSERT(m.WireSlot(99) == TrilogyLoot::kNone);
		m.Reset();
		TEST_ASSERT(m.EmuSlot(0) == TrilogyLoot::kNone);
		TEST_ASSERT(m.Assign(99) == 0);
	}

	void UnknownSlots()
	{
		TrilogyLoot::SlotMap m;
		m.Assign(23);
		TEST_ASSERT(m.EmuSlot(-1) == TrilogyLoot::kNone);
		TEST_ASSERT(m.EmuSlot(1) == TrilogyLoot::kNone);
		TEST_ASSERT(m.EmuSlot(30) == TrilogyLoot::kNone);
	}
};

#endif
