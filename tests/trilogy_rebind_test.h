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

#ifndef __EQEMU_TESTS_TRILOGY_REBIND_H
#define __EQEMU_TESTS_TRILOGY_REBIND_H

#include "cppunit/cpptest.h"
#include "../zone/trilogy_rebind.h"

#include <random>
#include <vector>

// zone/trilogy_rebind.h: which silent session does a packet from an unknown
// address continue?  The packets are laid out as the v29c client writes them.
class TrilogyRebindTest : public Test::Suite {
	typedef void (TrilogyRebindTest::*TestFunction)(void);

public:
	TrilogyRebindTest()
	{
		TEST_ADD(TrilogyRebindTest::ParsesClientHeaders);
		TEST_ADD(TrilogyRebindTest::RejectsShortPackets);
		TEST_ADD(TrilogyRebindTest::ResumesAfterDrop);
		TEST_ADD(TrilogyRebindTest::ResumesAcrossWrap);
		TEST_ADD(TrilogyRebindTest::LiveSessionIsNeverTaken);
		TEST_ADD(TrilogyRebindTest::NewLoginAndCloseNeverMatch);
		TEST_ADD(TrilogyRebindTest::EveryCounterMustFit);
		TEST_ADD(TrilogyRebindTest::SpawnIdAloneIsNoProof);
		TEST_ADD(TrilogyRebindTest::TwoSessionsBehindOneAddress);
		TEST_ADD(TrilogyRebindTest::LatePacketOfAClosedSession);
		TEST_ADD(TrilogyRebindTest::RandomPacketsHardlyEverMatch);
	}

private:
	using Header = TrilogyRebind::Header;
	using Peer   = TrilogyRebind::Peer;

	static constexpr uint16_t kRalban = (421 & 0x3FFF) | 0x4000; // 0x41A5

	static Peer Silent(uint64_t ms)
	{
		Peer p;
		p.have_seq  = true;
		p.last_seq  = 1000;
		p.have_arq  = true;
		p.last_arq  = 500;
		p.acked_arq = 0x0E96;
		p.next_arq  = 0x0E9F; // 0x0E97..0x0E9E are unacknowledged
		p.spawn_id  = kRalban;
		p.silent_ms = ms;
		return p;
	}

	static Header Update(uint16_t seq, uint16_t spawn_id = kRalban)
	{
		Header h;
		h.seq             = seq;
		h.has_update      = true;
		h.update_spawn_id = spawn_id;
		return h;
	}
	static Header Reliable(uint16_t seq, uint16_t arq)
	{
		Header h;
		h.seq     = seq;
		h.has_arq = true;
		h.arq     = arq;
		return h;
	}
	static Header Ack(uint16_t seq, uint16_t arsp)
	{
		Header h;
		h.seq      = seq;
		h.has_arsp = true;
		h.arsp     = arsp;
		return h;
	}

	static bool Parse(std::vector<uint8_t> bytes, Header& h)
	{
		bytes.insert(bytes.end(), 4, 0); // CRC, checked by the caller
		return TrilogyRebind::ParseHeader(bytes.data(), static_cast<int>(bytes.size()), h);
	}

	void ParsesClientHeaders()
	{
		Header h;

		// The F320 of 2026-12-24: ASQ only, SEQ 0x1234, spawn id A5 41
		TEST_ASSERT(Parse({0x10, 0x00, 0x12, 0x34, 0x01, 0xF3, 0x20, 0xA5, 0x41, 0x00, 0x37}, h));
		TEST_ASSERT(h.seq == 0x1234 && !h.has_arq && !h.has_arsp);
		TEST_ASSERT(h.has_update && h.update_spawn_id == kRalban);

		// The same with an ack and two ack mask bytes in front
		TEST_ASSERT(Parse({0x10, 0x24, 0x12, 0x35, 0x0E, 0x97, 0xFF, 0x01, 0x01, 0xF3, 0x20, 0xA5, 0x41}, h));
		TEST_ASSERT(h.has_arsp && h.arsp == 0x0E97 && h.has_update && h.update_spawn_id == kRalban);

		// Mask offset instead of an ack: two bytes that are not an ARSP
		TEST_ASSERT(Parse({0x02, 0x18, 0x12, 0x36, 0x0E, 0x97, 0x01, 0x01, 0xF5}, h));
		TEST_ASSERT(!h.has_arsp && h.has_arq && h.arq == 0x01F5);

		// Reliable, ack in front: a target change (0x6221)
		TEST_ASSERT(Parse({0x12, 0x04, 0x12, 0x37, 0x0E, 0x97, 0x01, 0xF6, 0x01, 0x07, 0x62, 0x21, 0x34, 0, 0, 0}, h));
		TEST_ASSERT(h.has_arsp && h.arsp == 0x0E97 && h.has_arq && h.arq == 0x01F6 && !h.has_update);

		// Bare ack, opener, close
		TEST_ASSERT(Parse({0x00, 0x04, 0x12, 0x38, 0x0E, 0x98}, h));
		TEST_ASSERT(h.has_arsp && h.arsp == 0x0E98 && !h.seqstart && !h.closing);
		TEST_ASSERT(Parse({0x32, 0x00, 0x00, 0x00, 0x01, 0xF6, 0x01, 0x00, 0xE8, 0x21}, h));
		TEST_ASSERT(h.seqstart);
		TEST_ASSERT(Parse({0x46, 0x00, 0x12, 0x39, 0x01, 0xF7}, h));
		TEST_ASSERT(h.closing && !h.seqstart);
	}

	void RejectsShortPackets()
	{
		// Every prefix of a full header must parse inside its bytes or fail
		const std::vector<uint8_t> full = {0x12, 0xF4, 0x12, 0x37, 0x0E, 0x97, 1, 2, 3, 4, 5, 6, 7, 8,
		                                   9, 10, 11, 12, 13, 14, 15, 0x01, 0xF6, 0x01, 0x07, 0xF3, 0x20, 0xA5, 0x41};
		for (size_t n = 0; n <= full.size(); ++n) {
			Header     h;
			const bool ok = Parse(std::vector<uint8_t>(full.begin(), full.begin() + n), h);
			TEST_ASSERT(ok == (n >= 23)); // SEQ, ARSP, 15 mask bytes, ARQ
		}
	}

	void ResumesAfterDrop()
	{
		using TrilogyRebind::Continues;
		TEST_ASSERT(Continues(Update(1015), Silent(5000)));
		TEST_ASSERT(Continues(Reliable(1300, 501), Silent(5000)));  // new packet, or the first one lost
		TEST_ASSERT(Continues(Reliable(1300, 500), Silent(5000)));  // our ACK was lost
		TEST_ASSERT(Continues(Reliable(1300, 540), Silent(5000)));  // 39 more were lost
		TEST_ASSERT(Continues(Ack(1005, 0x0E96), Silent(5000)));    // nothing new received
		TEST_ASSERT(Continues(Ack(1005, 0x0E9E), Silent(5000)));    // all of it received
		TEST_ASSERT(Continues(Update(1060), Silent(20000)));
		TEST_ASSERT(Continues(Reliable(4600, 510), Silent(20000))); // 20 s of resending at full rate
	}

	void ResumesAcrossWrap()
	{
		using TrilogyRebind::Continues;
		Peer p      = Silent(5000);
		p.last_seq  = 0xFFFA;
		p.last_arq  = 0xFFFE;
		p.acked_arq = 0xFFFD;
		p.next_arq  = 0x0004;
		TEST_ASSERT(Continues(Update(0x0003), p));
		TEST_ASSERT(!Continues(Update(0xFFF0), p));
		TEST_ASSERT(Continues(Reliable(0x0050, 0x0002), p));
		TEST_ASSERT(Continues(Ack(0x0001, 0xFFFF), p));
		TEST_ASSERT(Continues(Ack(0x0001, 0x0003), p));
		TEST_ASSERT(!Continues(Ack(0x0001, 0x0004), p)); // we never sent that one
	}

	void LiveSessionIsNeverTaken()
	{
		for (const Header& h : {Update(1001), Reliable(1001, 501), Ack(1001, 0x0E97)}) {
			TEST_ASSERT(!TrilogyRebind::Continues(h, Silent(0)));
			TEST_ASSERT(!TrilogyRebind::Continues(h, Silent(TrilogyRebind::kQuietMs - 1)));
			TEST_ASSERT(TrilogyRebind::Continues(h, Silent(TrilogyRebind::kQuietMs)));
		}
	}

	void NewLoginAndCloseNeverMatch()
	{
		Header h   = Reliable(1001, 501);
		h.seqstart = true;
		TEST_ASSERT(!TrilogyRebind::Continues(h, Silent(5000)));
		h          = Reliable(1001, 501);
		h.closing  = true;
		TEST_ASSERT(!TrilogyRebind::Continues(h, Silent(5000)));
		TEST_ASSERT(!TrilogyRebind::Continues(Reliable(1, 1), Peer{})); // nothing received yet
	}

	void EveryCounterMustFit()
	{
		using TrilogyRebind::Continues;
		TEST_ASSERT(!Continues(Reliable(1000, 501), Silent(5000)));  // SEQ already used
		TEST_ASSERT(!Continues(Reliable(990, 501), Silent(5000)));   // stale
		TEST_ASSERT(!Continues(Reliable(3000, 501), Silent(5000)));  // more than 5 s of sending
		TEST_ASSERT(!Continues(Reliable(1010, 621), Silent(5000)));  // more than 120 in flight
		TEST_ASSERT(!Continues(Reliable(1010, 379), Silent(5000)));
		TEST_ASSERT(!Continues(Ack(1005, 0x0E95), Silent(5000)));    // acks never go back
		TEST_ASSERT(!Continues(Ack(1005, 0x0E9F), Silent(5000)));    // not sent yet

		Header h = Reliable(1010, 501); // a good ARQ does not excuse a bad ARSP
		h.has_arsp = true;
		h.arsp     = 0x2000;
		TEST_ASSERT(!Continues(h, Silent(5000)));
		h          = Update(1010);      // nor does the spawn id
		h.has_arsp = true;
		h.arsp     = 0x2000;
		TEST_ASSERT(!Continues(h, Silent(5000)));
	}

	void SpawnIdAloneIsNoProof()
	{
		using TrilogyRebind::Continues;
		TEST_ASSERT(!Continues(Update(1010, kRalban + 1), Silent(5000)));
		TEST_ASSERT(!Continues(Update(1000 + 64 + 50 + 1), Silent(5000))); // SEQ has to be close
		TEST_ASSERT(!Continues(Update(30000), Silent(5000)));
		Header bare;
		bare.seq = 1001;
		TEST_ASSERT(!Continues(bare, Silent(5000))); // SEQ alone is not either
	}

	// Two players behind one address drop together.  Each packet finds its own
	// session; where both would fit, the server sees two matches and drops it.
	void TwoSessionsBehindOneAddress()
	{
		using TrilogyRebind::Continues;
		const Peer a = Silent(5000);
		Peer       b = Silent(5000);
		b.last_seq  = 1040;
		b.last_arq  = 9000;
		b.acked_arq = 0x2100;
		b.next_arq  = 0x2103;
		b.spawn_id  = kRalban + 1;

		TEST_ASSERT(Continues(Update(1050), a) && !Continues(Update(1050), b));
		TEST_ASSERT(!Continues(Update(1050, kRalban + 1), a) && Continues(Update(1050, kRalban + 1), b));
		TEST_ASSERT(Continues(Reliable(1050, 501), a) && !Continues(Reliable(1050, 501), b));
		TEST_ASSERT(!Continues(Ack(1050, 0x2101), a) && Continues(Ack(1050, 0x2101), b));

		b.last_arq = 520;
		TEST_ASSERT(Continues(Reliable(1050, 501), a) && Continues(Reliable(1050, 501), b));
	}

	// Its own session is gone, so it must not fit the other silent one.
	void LatePacketOfAClosedSession()
	{
		Peer other      = Silent(5000);
		other.last_seq  = 7000;
		other.last_arq  = 20000;
		other.acked_arq = 0x3000;
		other.next_arq  = 0x3001;
		other.spawn_id  = kRalban + 7;
		TEST_ASSERT(!TrilogyRebind::Continues(Update(1001), other));
		TEST_ASSERT(!TrilogyRebind::Continues(Reliable(1001, 501), other));
		TEST_ASSERT(!TrilogyRebind::Continues(Ack(1001, 0x0E97), other));
	}

	void RandomPacketsHardlyEverMatch()
	{
		std::mt19937 rng(20261224);
		const Peer   p    = Silent(20000);
		int          arq  = 0, ack = 0, update = 0;
		const int    kTry = 1000000;
		for (int i = 0; i < kTry; ++i) {
			const uint16_t a = static_cast<uint16_t>(rng());
			const uint16_t b = static_cast<uint16_t>(rng());
			arq    += TrilogyRebind::Continues(Reliable(a, b), p);
			ack    += TrilogyRebind::Continues(Ack(a, b), p);
			update += TrilogyRebind::Continues(Update(a), p); // even knowing the spawn id
		}
		TEST_ASSERT(arq < kTry / 2000);
		TEST_ASSERT(ack < kTry / 20000);
		TEST_ASSERT(update < kTry / 200);
	}
};

#endif
