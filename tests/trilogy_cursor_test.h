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

#ifndef __EQEMU_TESTS_TRILOGY_CURSOR_H
#define __EQEMU_TESTS_TRILOGY_CURSOR_H

#include "cppunit/cpptest.h"
#include "../zone/trilogy_cursor.h"

#include <map>
#include <random>

// Runs zone/trilogy_cursor.h against a model of the v29c client (the functions
// named in that header).  After every move the server's rows must hold exactly
// what the client shows, in the same places.
class TrilogyCursorTest : public Test::Suite {
	typedef void (TrilogyCursorTest::*TestFunction)(void);

public:
	TrilogyCursorTest()
	{
		TEST_ADD(TrilogyCursorTest::PutStackBack);
		TEST_ADD(TrilogyCursorTest::PartialMergeKeepsRest);
		TEST_ADD(TrilogyCursorTest::SwapKeepsDisplacedItem);
		TEST_ADD(TrilogyCursorTest::WornSwapLeavesWornSlotEmpty);
		TEST_ADD(TrilogyCursorTest::SwapWithFullBag);
		TEST_ADD(TrilogyCursorTest::ThrownWeaponSplit);
		TEST_ADD(TrilogyCursorTest::OneDeliveryAtATime);
		TEST_ADD(TrilogyCursorTest::RefusedDuplicateIsKept);
		TEST_ADD(TrilogyCursorTest::RandomMoves);
	}

private:
	using Stack = TrilogyCursor::Stack;

	struct Store {
		std::map<int, Stack> rows;
		bool                 clobbered = false;

		Stack Read(int slot)
		{
			auto it = rows.find(slot);
			return it == rows.end() ? Stack{} : it->second;
		}
		void Put(int slot, Stack s)
		{
			if (rows.count(slot)) clobbered = true;
			rows[slot] = s;
		}
		void MoveRow(int from, int to)
		{
			auto it = rows.find(from);
			if (it == rows.end()) return;
			Stack s = it->second;
			rows.erase(it);
			Put(to, s);
		}
		void SetCharges(int slot, int n) { rows[slot].charges = n; }
		void DeleteRow(int slot) { rows.erase(slot); }
		void SplitRow(int from, int to, int n)
		{
			Stack s   = rows[from];
			s.charges = n;
			Put(to, s);
		}
		bool HasContents(int base)
		{
			auto it = rows.lower_bound(base);
			return it != rows.end() && it->first < base + 10;
		}
		void MoveContents(int from, int to)
		{
			for (int i = 0; i < 10; ++i) MoveRow(from + i, to + i);
		}
		int AllocCursorRow()
		{
			int last = 0;
			for (auto &r : rows) if (TrilogyCursor::IsCursorRow(r.first)) last = r.first;
			if (last == 0) return TrilogyCursor::kCursorSlot;
			return last == TrilogyCursor::kCursorSlot ? 8001 : last + 1;
		}
	};

	static Stack Gem(uint32_t id, int n) { return Stack{id, n, true}; }
	static Stack Thing(uint32_t id) { return Stack{id, 1, false}; }

	void PutStackBack()
	{
		Store db;
		db.rows[330] = Gem(25814, 9);
		auto r = TrilogyCursor::ExecuteMove(db, 330, 330, 0, true);
		TEST_ASSERT(r.residual == -1);
		TEST_ASSERT(db.rows.size() == 1);
		TEST_ASSERT(db.rows[330].charges == 9);
	}

	void PartialMergeKeepsRest()
	{
		Store db;
		db.rows[251] = Gem(1, 15);
		db.rows[252] = Gem(1, 12);
		auto r = TrilogyCursor::ExecuteMove(db, 251, 252, 8, true);
		TEST_ASSERT(db.rows[252].charges == 20);
		TEST_ASSERT(r.residual == 251);
		TEST_ASSERT(db.rows[251].charges == 7);
		r = TrilogyCursor::ExecuteMove(db, r.residual, 253, 0, true);
		TEST_ASSERT(r.residual == -1);
		TEST_ASSERT(db.rows[253].charges == 7);
		TEST_ASSERT(db.rows.count(251) == 0);
	}

	void SwapKeepsDisplacedItem()
	{
		Store db;
		db.rows[251] = Thing(1);
		db.rows[252] = Thing(2);
		auto r = TrilogyCursor::ExecuteMove(db, 251, 252, 0, true);
		TEST_ASSERT(db.rows[252].item_id == 1);
		TEST_ASSERT(r.residual >= 0 && db.rows[r.residual].item_id == 2);
	}

	void WornSwapLeavesWornSlotEmpty()
	{
		Store db;
		db.rows[13] = Thing(1);
		db.rows[24] = Thing(2);
		auto r = TrilogyCursor::ExecuteMove(db, 13, 24, 0, true);
		TEST_ASSERT(db.rows.count(13) == 0);
		TEST_ASSERT(r.residual == 33 && db.rows[33].item_id == 2);
	}

	void SwapWithFullBag()
	{
		// A ring from one bag, dropped on another bag that holds an item, with
		// something already waiting for the cursor.
		Store db;
		db.rows[251] = Thing(1);
		db.rows[25]  = Thing(50);
		db.rows[273] = Thing(51);
		db.rows[33]  = Thing(60);
		auto r = TrilogyCursor::ExecuteMove(db, 251, 25, 0, true);
		TEST_ASSERT(r.residual == 33 && db.rows[33].item_id == 50);
		TEST_ASSERT(db.rows[353].item_id == 51);
		TEST_ASSERT(db.rows[8001].item_id == 60);
		r = TrilogyCursor::ExecuteMove(db, 33, 28, 0, true);
		TEST_ASSERT(db.rows[28].item_id == 50 && db.rows[303].item_id == 51);
		TEST_ASSERT(!db.clobbered);
	}

	void ThrownWeaponSplit()
	{
		Store db;
		db.rows[11] = Gem(7, 10);
		TrilogyCursor::ExecuteMove(db, 11, 22, 9, false);
		TEST_ASSERT(db.rows[11].charges == 1);
		TEST_ASSERT(db.rows[22].charges == 9);
	}

	static TrilogyCursor::Delivery Item(uint32_t id) { return TrilogyCursor::Delivery{id, 1, {}}; }

	void OneDeliveryAtATime()
	{
		TrilogyCursor::DeliveryQueue q;
		TEST_ASSERT(q.Offer(Item(1)) != nullptr);
		TEST_ASSERT(q.Offer(Item(1)) == nullptr);
		q.Pulled(); // {0, 0, 0}: the cursor is full now, not empty
		TEST_ASSERT(q.Offer(Item(1)) == nullptr);
		TEST_ASSERT(q.ItemId() == 1);
		TEST_ASSERT(q.Cleared() != nullptr);
		q.Pulled();
		TEST_ASSERT(q.Cleared() != nullptr);
		q.Pulled();
		TEST_ASSERT(q.Cleared() == nullptr);
		TEST_ASSERT(q.ItemId() == 0);
	}

	void RefusedDuplicateIsKept()
	{
		TrilogyCursor::DeliveryQueue q;
		q.Offer(Item(1));
		q.Holding(1, 3); // lifted before the item reached the client
		TEST_ASSERT(q.RefusedDuplicate());
		TEST_ASSERT(!q.RefusedDuplicate()); // the next {0, -1, 0} is a real destroy
		TEST_ASSERT(q.Cleared() != nullptr);
	}

	// The client: 0x463651 / 0x4a1c7c / 0x4870ed / 0x494884 / 0x4dd0c2.
	struct Client {
		std::map<int, Stack> slot;   // DB slot numbers, for easy comparison
		Stack                cursor;
		std::deque<Stack>    list;

		// Returns the count the client puts in the packet, or -1 for no packet.
		int Drop(int to)
		{
			Stack &d = slot[to];
			if (d.item_id == cursor.item_id && cursor.stackable) {
				const int n = std::min(20 - d.charges, cursor.charges);
				if (n <= 0) return -1;
				d.charges += n;
				cursor.charges -= n;
				if (cursor.charges == 0) cursor = Stack{};
				return n;
			}
			std::swap(d, cursor);
			return 0;
		}
	};

	void RandomMoves()
	{
		std::mt19937 rng(20011821);
		auto roll = [&](int n) { return static_cast<int>(rng() % n); };

		for (int round = 0; round < 300; ++round) {
			Store                        db;
			Client                       cl;
			TrilogyCursor::DeliveryQueue q;
			int                          held = -1; // the session's cursor_from_db
			int                          refused = 0;

			// Worn, general, bag contents and the trade window.
			const std::vector<int> slots = {13, 22, 26, 27, 251, 252, 253, 254, 255, 9100, 9101, 9102};

			auto find_row = [&](uint32_t id, int charges) {
				int best = -1;
				for (auto &r : db.rows)
					if (TrilogyCursor::IsCursorRow(r.first) && r.second.item_id == id &&
					    (best < 0 || (r.second.charges == charges && db.rows[best].charges != charges)))
						best = r.first;
				return best;
			};
			// The client's own turn: take what we sent, and answer.
			auto deliver = [&](const TrilogyCursor::Delivery *d) {
				if (!d) return;
				if (cl.cursor.item_id == d->item_id) { ++refused; return; }
				cl.list.push_back(Stack{d->item_id, d->charges, d->item_id < 10});
			};
			auto pull = [&] {
				if (cl.cursor.item_id || cl.list.empty()) return;
				cl.cursor = cl.list.front();
				cl.list.pop_front();
				q.Pulled();
				held = find_row(q.ItemId(), q.Charges());
			};

			for (int step = 0; step < 200; ++step) {
				const int s  = slots[roll(static_cast<int>(slots.size()))];
				const int op = roll(4);
				if (op == 0) { // an item arrives for the cursor
					if (q.Waiting() < 4) {
						const uint32_t id = 1 + roll(12);
						const Stack    n  = id < 10 ? Gem(id, 1 + roll(5)) : Thing(id);
						db.Put(db.AllocCursorRow(), n);
						deliver(q.Offer(TrilogyCursor::Delivery{id, static_cast<int16_t>(n.charges), {}}));
					}
				} else if (cl.cursor.item_id == 0) { // lift
					Stack &c = cl.slot[s];
					if (c.item_id && c.stackable && c.charges > 1 && roll(2)) {
						const int n = 1 + roll(c.charges - 1);
						cl.cursor         = c;
						cl.cursor.charges = n;
						c.charges -= n;
						const int row = db.AllocCursorRow();
						db.SplitRow(s, row, n);
						db.SetCharges(s, db.rows[s].charges - n);
						held = row;
						q.Holding(cl.cursor.item_id, static_cast<int16_t>(n));
					} else if (c.item_id) {
						std::swap(c, cl.cursor);
						held = s;
						q.Holding(cl.cursor.item_id, static_cast<int16_t>(cl.cursor.charges));
					}
				} else { // drop
					const int n = cl.Drop(s);
					if (n >= 0) {
						auto r = TrilogyCursor::ExecuteMove(db, held, s, static_cast<uint32_t>(n), true);
						held   = r.residual;
						if (held >= 0) q.Holding(db.rows[held].item_id, static_cast<int16_t>(db.rows[held].charges));
						else           deliver(q.Cleared());
					}
				}
				pull();

				TEST_ASSERT(!db.clobbered);
				TEST_ASSERT(refused == 0);
				TEST_ASSERT((held >= 0) == (cl.cursor.item_id != 0));
				if (held >= 0) {
					TEST_ASSERT(db.Read(held).item_id == cl.cursor.item_id);
					TEST_ASSERT(db.Read(held).charges == cl.cursor.charges);
				}
				for (int c : slots) {
					if (c == held) { // lifted: still in the row, gone from the client
						TEST_ASSERT(cl.slot[c].item_id == 0);
						continue;
					}
					TEST_ASSERT(db.Read(c).item_id == cl.slot[c].item_id);
					if (cl.slot[c].item_id) TEST_ASSERT(db.Read(c).charges == cl.slot[c].charges);
				}
			}
		}
	}
};

#endif
