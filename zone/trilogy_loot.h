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


#ifndef TRILOGY_LOOT_H
#define TRILOGY_LOOT_H

#include <cstdint>

// The slot numbers an open corpse shows the 2001 client.
//
// The client keeps 30 items (0x2052 / 0x2056 in 0x496743).  It files an item
// under the slot number it came with, 0 to 29, and reads 30 to 399 as "item
// (n - 30) % 10 of the bag in slot (n - 30) / 10".  So numbers start at 0: with
// 1 to 30 the last item was taken for something inside the bag in slot 0.
// A negative slot in the loot answer means "you may not loot that" (0x4960f2).
namespace TrilogyLoot {

constexpr int     kSlots = 30;
constexpr int16_t kNone  = -1;

class SlotMap {
public:
	SlotMap() { Reset(); }

	void Reset()
	{
		for (auto& e : m_emu) e = kNone;
		m_next = 0;
	}

	// The client's slot for the next item, or kNone when the corpse is full.
	int16_t Assign(int16_t emu_slot)
	{
		if (m_next >= kSlots) return kNone;
		m_emu[m_next] = emu_slot;
		return m_next++;
	}

	int16_t EmuSlot(int16_t wire_slot) const
	{
		return (wire_slot >= 0 && wire_slot < kSlots) ? m_emu[wire_slot] : kNone;
	}

	int16_t WireSlot(int16_t emu_slot) const
	{
		for (int16_t i = 0; i < m_next; ++i)
			if (m_emu[i] == emu_slot) return i;
		return kNone;
	}

private:
	int16_t m_emu[kSlots];
	int16_t m_next = 0;
};

} // namespace TrilogyLoot

#endif
