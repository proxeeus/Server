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

#ifndef TRILOGY_CURSOR_H
#define TRILOGY_CURSOR_H

// ============================================================
// What the v29c client does with its cursor, its stacks and its trade window,
// as rules the server can follow.  Everything here was read out of eqgame.exe:
//
//   0x463651  every ordinary move.  Same stackable item on both ends: merge
//             through 0x4a1c7c.  Otherwise the two slots trade places and
//             0x212c {from, to, 0} goes out.
//   0x4a1c7c  the merge.  It fills the target up to 20 and sends
//             {from, to, n} with n = the units that MOVED; what did not fit
//             stays in `from`.
//   0x4870ed  the stack-split window: {slot, 0, n} lifts n units.
//   0x4b3a16  thrown weapons: {11, 21, n} moves n units into an EMPTY slot.
//   0x494884  an item sent with 0x2178 goes on a list of 36.  If the cursor or
//             the list already holds the same item id the client destroys the
//             new one and answers {slot, -1, 0}.
//   0x4dd0c2  with the cursor empty, the next listed item is put on it, and
//             the client says so: {slot, 0, 0}.  We send slot 0, so that
//             arrives as {0, 0, 0} and means "the cursor is now FULL".
//             A bag is emptied as it is put there, then filled from the list:
//             bag slot 10000 + key, its contents 30000 + index * 100 + key.
//             So the contents have to be on the list BEFORE the bag is taken.
//
// So after a drop from the cursor there can still be something on it: the item
// that was displaced, or the rest of a stack.  ExecuteMove returns its slot.
//
// Header-only and free of zone headers so tests/trilogy_cursor_test.h can run
// it against a model of the client.
// ============================================================

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace TrilogyCursor {

// DB slots.  33 is the cursor and 8001+ the items waiting behind it; 9100-9107
// hold what is in the trade window (client slots 3000-3007) and 9110-9189 the
// contents of a bag in it.  9000-9009 and 9999 are scratch.
constexpr int kCursorSlot       = 33;
constexpr int kCursorBagBase    = 351;
constexpr int kCursorQueueBegin = 8000;
constexpr int kCursorQueueEnd   = 8999;
constexpr int kTempBagBase      = 9000;
constexpr int kStageBegin       = 9100;
constexpr int kStageEnd         = 9107;
constexpr int kStageBagBegin    = 9110;
constexpr int kStageBagEnd      = 9189;
constexpr int kTempSlot         = 9999;

inline bool IsCursorRow(int slot)
{
	return slot == kCursorSlot || (slot >= kCursorQueueBegin && slot <= kCursorQueueEnd);
}
inline bool IsStageSlot(int slot) { return slot >= kStageBegin && slot <= kStageEnd; }
inline bool IsWornSlot(int slot) { return (slot >= 1 && slot <= 20) || slot == 22; }

// First of the 10 content slots of a bag at `slot`, or -1 if it can't hold any.
inline int BagContentBase(int slot)
{
	if (slot >= 23 && slot <= 30)     return 251 + (slot - 23) * 10;
	if (slot == kCursorSlot || slot == kCursorQueueBegin) return kCursorBagBase;
	if (slot >= 2000 && slot <= 2007) return 2031 + (slot - 2000) * 10;
	if (IsStageSlot(slot))            return kStageBagBegin + (slot - kStageBegin) * 10;
	return -1;
}

// The client has one packet per kind of item (items.itemclass: 0 common, 1 bag,
// 2 book), for its cursor, the loot window and a world container.  The last has
// none for a bag.
inline uint16_t CursorOpcode(int itemclass)
{
	return itemclass == 1 ? 0x7921 : itemclass == 2 ? 0x7a21 : 0x7821;
}
inline uint16_t LootOpcode(int itemclass)
{
	return itemclass == 1 ? 0x5320 : itemclass == 2 ? 0x5620 : 0x5220;
}
inline uint16_t StationOpcode(int itemclass) { return itemclass == 2 ? 0xfc20 : 0xfb20; }

// Slots that tie a bag on the client's list to its contents (0x4dd0c2).
constexpr int kBagKeys = 100;
inline int16_t BagWireSlot(int key) { return static_cast<int16_t>(10000 + key); }
inline int16_t BagContentWireSlot(int key, int index)
{
	return static_cast<int16_t>(30000 + index * 100 + key);
}
inline bool IsBagWireSlot(uint32_t wire) { return wire >= 10000 && wire < 10000 + kBagKeys; }

struct Stack {
	uint32_t item_id   = 0; // 0 = empty slot
	int      charges   = 0;
	bool     stackable = false;
};

enum class MoveAction { None, Fail, Move, Split, Merge, Swap };

struct MovePlan {
	MoveAction action      = MoveAction::None;
	int        moved       = 0;     // units, for Split and Merge
	bool       source_left = false; // something is in the source slot afterwards
};

inline MovePlan PlanMove(bool same_slot, const Stack &src, const Stack &dst, uint32_t client_count)
{
	MovePlan p;
	// The row never left its slot when the client lifted the stack, so putting
	// it back is nothing to do.  Merging it with itself is what destroyed stacks.
	if (same_slot) return p;
	if (src.item_id == 0) {
		p.action = MoveAction::Fail;
		return p;
	}

	const int count = (client_count > 0 && client_count <= 0x7FFF) ? static_cast<int>(client_count) : 0;

	if (dst.item_id == 0) {
		if (count > 0 && src.stackable && count < src.charges) {
			p.action      = MoveAction::Split;
			p.moved       = count;
			p.source_left = true;
			return p;
		}
		p.action = MoveAction::Move;
		return p;
	}

	if (count > 0 && src.stackable && src.item_id == dst.item_id) {
		p.action      = MoveAction::Merge;
		p.moved       = std::min(count, src.charges);
		p.source_left = p.moved < src.charges;
		return p;
	}

	p.action      = MoveAction::Swap;
	p.source_left = true;
	return p;
}

struct MoveResult {
	MovePlan plan;
	int      from_db  = -1; // where the source row was when the move ran
	int      residual = -1; // slot of what is still in the source, or -1
};

// Runs a client move on a store of inventory rows.  Store provides:
//   Stack Read(int slot);                 void MoveRow(int from, int to);
//   void  SetCharges(int slot, int n);    void DeleteRow(int slot);
//   void  SplitRow(int from, int to, int n);   // copies n units, source untouched
//   bool  HasContents(int base);          void MoveContents(int from_base, int to_base);
//   int   AllocCursorRow();               // -1 when there is none
template <class Store>
bool FreeCursorFront(Store &db)
{
	if (db.HasContents(kCursorBagBase)) return false;
	if (db.Read(kCursorSlot).item_id == 0) return true;
	const int c = db.AllocCursorRow();
	if (c < 0) return false;
	db.MoveRow(kCursorSlot, c);
	return true;
}

template <class Store>
MoveResult ExecuteMove(Store &db, int from_db, int to_db, uint32_t client_count, bool from_cursor)
{
	MoveResult  res;
	const Stack src = db.Read(from_db);
	const Stack dst = (from_db == to_db) ? src : db.Read(to_db);

	res.plan    = PlanMove(from_db == to_db, src, dst, client_count);
	res.from_db = from_db;
	if (res.plan.action == MoveAction::None || res.plan.action == MoveAction::Fail) return res;

	// Whatever stays in the source slot is on the client's CURSOR.  It can wait
	// in the slot the player lifted the first item from, except in a worn slot
	// (the server would equip it) or, for a bag with things in it, in a slot
	// that has no room for bag contents.
	if (from_cursor && res.plan.source_left) {
		const bool full_bag = res.plan.action == MoveAction::Swap &&
		                      BagContentBase(to_db) >= 0 && db.HasContents(BagContentBase(to_db));
		int c = -1;
		if (full_bag && BagContentBase(from_db) < 0 && FreeCursorFront(db)) c = kCursorSlot;
		else if (IsWornSlot(from_db)) c = db.AllocCursorRow();
		if (c >= 0) {
			db.MoveRow(from_db, c);
			from_db = c;
		}
	}
	res.from_db = from_db;

	const int  from_base     = BagContentBase(from_db);
	const int  to_base       = BagContentBase(to_db);
	const bool both_can_hold = from_base >= 0 && to_base >= 0 && from_base != to_base;

	switch (res.plan.action) {
	case MoveAction::Move:
		db.MoveRow(from_db, to_db);
		if (both_can_hold && db.HasContents(from_base)) db.MoveContents(from_base, to_base);
		break;
	case MoveAction::Split:
		db.SplitRow(from_db, to_db, res.plan.moved);
		db.SetCharges(from_db, src.charges - res.plan.moved);
		break;
	case MoveAction::Merge:
		db.SetCharges(to_db, dst.charges + res.plan.moved);
		if (res.plan.source_left) db.SetCharges(from_db, src.charges - res.plan.moved);
		else                      db.DeleteRow(from_db);
		break;
	case MoveAction::Swap:
		db.MoveRow(from_db, kTempSlot);
		db.MoveRow(to_db, from_db);
		db.MoveRow(kTempSlot, to_db);
		if (both_can_hold) {
			db.MoveContents(from_base, kTempBagBase);
			db.MoveContents(to_base, from_base);
			db.MoveContents(kTempBagBase, to_base);
		}
		break;
	default:
		break;
	}

	res.residual = res.plan.source_left ? from_db : -1;
	return res;
}

// One item for the client's cursor, ready to send.
struct Delivery {
	uint32_t             item_id = 0;
	int16_t              charges = 0;
	std::vector<uint8_t> wire;
	uint16_t             opcode = 0x7821;
	// A bag whose contents may still be on their way into the inventory.  It
	// waits for Settle, because the client needs the contents first.
	bool                 filling = false;
};

// Follows what is on the client's cursor and releases one item at a time.  An
// item goes out only when the cursor is empty and the client has taken the one
// before, so it never meets another of the same id (0x494884 would destroy it).
//
// The functions that return a Delivery return the one to send now, or nullptr.
// The pointer is good until the next call.
class DeliveryQueue {
public:
	const Delivery *Offer(Delivery d)
	{
		m_pending.push_back(std::move(d));
		return Release();
	}

	// Every bag has its contents by now.
	const Delivery *Settle()
	{
		for (auto &d : m_pending) d.filling = false;
		return Release();
	}

	// True while the last bag offered is still being filled.
	bool FillingBag() const { return !m_pending.empty() && m_pending.back().filling; }

	// {0, 0, 0}: the client moved the item we sent onto its cursor.
	void Pulled()
	{
		m_held         = true;
		m_held_id      = m_sent ? m_sent->item_id : 0;
		m_held_charges = m_sent ? m_sent->charges : 0;
		m_sent.reset();
	}

	// The player lifted an item, or a drop left this one on the cursor.
	void Holding(uint32_t item_id, int16_t charges)
	{
		m_held         = true;
		m_held_id      = item_id;
		m_held_charges = charges;
	}

	// Nothing on the cursor any more.
	const Delivery *Cleared()
	{
		if (!m_held) m_sent.reset(); // placed without a {0, 0, 0} first
		m_held         = false;
		m_held_id      = 0;
		m_held_charges = 0;
		return Release();
	}

	// {0, -1, 0}.  True if it is the client refusing the item in flight because
	// the player had just lifted one of the same id: that item is kept for later
	// and nothing on the cursor was destroyed.
	bool RefusedDuplicate()
	{
		if (!m_held || !m_sent || m_sent->item_id != m_held_id) return false;
		m_pending.push_front(std::move(*m_sent));
		m_sent.reset();
		return true;
	}

	void Forget(uint32_t item_id)
	{
		m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
		    [&](const Delivery &d) { return d.item_id == item_id; }), m_pending.end());
	}

	bool     IsHeld() const { return m_held; }
	uint32_t ItemId() const { return m_held ? m_held_id : (m_sent ? m_sent->item_id : 0); }
	int16_t  Charges() const { return m_held ? m_held_charges : (m_sent ? m_sent->charges : 0); }
	size_t   Waiting() const { return m_pending.size(); }

private:
	const Delivery *Release()
	{
		if (m_held || m_sent || m_pending.empty() || m_pending.front().filling) return nullptr;
		m_sent = std::move(m_pending.front());
		m_pending.pop_front();
		return &*m_sent;
	}

	bool                    m_held         = false;
	uint32_t                m_held_id      = 0;
	int16_t                 m_held_charges = 0;
	std::optional<Delivery> m_sent; // sent, not on the cursor yet
	std::deque<Delivery>    m_pending;
};

} // namespace TrilogyCursor

#endif // TRILOGY_CURSOR_H
