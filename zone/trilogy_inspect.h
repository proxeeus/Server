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

#ifndef TRILOGY_INSPECT_H
#define TRILOGY_INSPECT_H

#include "../common/types.h"
#include "../common/patches/trilogy_structs.h"

#include <cstdio>
#include <cstring>

// Fills in the v29c client's inspect window.  Pure functions, so the unit tests
// can run them (tests/trilogy_inspect_test.h).
namespace TrilogyInspect {

using Answer = Trilogy::structs::InspectAnswer_Struct;

constexpr int kSlots       = 22; // 0 is the cursor, 1-20 worn, 21 ammo
constexpr int kEmuAmmoSlot = 22; // EQ::invslot::slotAmmo: a power source sits at 21

// The item images the client loads (0x46b07e): four sheets of 192 from 500 on.
// The entries after them are empty, and the inspect window follows the pointer
// without looking, so a later era's icon number would crash the client.
constexpr int kFirstIcon = 500;
constexpr int kLastIcon  = 1267;

// EQ::invslot slot for a client slot, -1 for the cursor and out of range.
inline int EmuSlot(int wire_slot)
{
	if (wire_slot < 1 || wire_slot >= kSlots) {
		return -1;
	}
	return wire_slot == 21 ? kEmuAmmoSlot : wire_slot;
}

// 500 for an image the client lacks: what it does itself with such an item in
// its own inventory (0x4939b0).
inline int16 WireIcon(int64_t icon)
{
	return static_cast<int16>(icon >= kFirstIcon && icon <= kLastIcon ? icon : kFirstIcon);
}

inline void ClearSlot(Answer& answer, int wire_slot)
{
	std::memset(answer.item_names[wire_slot], 0, sizeof(answer.item_names[wire_slot]));
	answer.item_icons[wire_slot] = -1;
}

inline void Clear(Answer& answer)
{
	std::memset(&answer, 0, sizeof(answer));
	for (int i = 0; i < kSlots; ++i) {
		ClearSlot(answer, i);
	}
}

inline void SetItem(Answer& answer, int wire_slot, const char* name, int64_t icon)
{
	if (wire_slot < 1 || wire_slot >= kSlots) {
		return;
	}
	std::snprintf(answer.item_names[wire_slot], sizeof(answer.item_names[wire_slot]), "%s", name);
	answer.item_icons[wire_slot] = WireIcon(icon);
}

inline void SetText(Answer& answer, const char* text)
{
	std::snprintf(answer.text, sizeof(answer.text), "%s", text);
}

// An answer another player's client sent.  Ends every string, keeps the icons
// to images that exist, and drops what that player holds on the cursor.
inline void Sanitize(Answer& answer)
{
	ClearSlot(answer, 0);
	for (int i = 1; i < kSlots; ++i) {
		answer.item_names[i][sizeof(answer.item_names[i]) - 1] = '\0';
		if (answer.item_icons[i] < 0) {
			answer.item_icons[i] = -1;
		} else {
			answer.item_icons[i] = WireIcon(answer.item_icons[i]);
		}
	}
	answer.text[sizeof(answer.text) - 1]   = '\0';
	answer.title[sizeof(answer.title) - 1] = '\0';
}

} // namespace TrilogyInspect

#endif
