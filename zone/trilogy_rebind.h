#ifndef EQEMU_ZONE_TRILOGY_REBIND_H
#define EQEMU_ZONE_TRILOGY_REBIND_H

#include <algorithm>
#include <cstdint>

// Recognising a v29c client that comes back from a short network drop under a
// new address or port (Docker's UDP forwarding hands the same client socket a
// new source port after a gap).  The EQNetwork header carries no connection id,
// so the only proof is that its counters carry on where a silent session
// stopped.  Pure functions, so the unit tests can run them
// (tests/trilogy_rebind_test.h).
namespace TrilogyRebind {

// A session this recently heard from is in use, and is never given away.
constexpr uint64_t kQuietMs = 3000;

// The client keeps at most 0x78 reliable packets in flight (eqgame.exe 0x4f3e40),
// so an ARQ it sends is never further than this from the last one we received.
constexpr int kMaxArqDistance = 0x78;

// SEQ goes up by one for every datagram the client sends, resends included
// (0x4f4280), and it keeps counting while nothing gets through.  It limits a zone
// connection to 0x1400 bytes per second, 28 or more per datagram (0x4f7b50).
constexpr uint64_t kMaxSeqPerSecond = 0x1400 / 28 + 1;
// With no reliable packet waiting it sends little but 0xf320, one per 300 ms for
// each spawn it moves (0x4d5d0f).
constexpr uint64_t kIdleSeqPerSecond = 10;
constexpr uint64_t kSeqSlack         = 64;
constexpr uint64_t kMaxSeqAhead      = 0x3000;

// The header fields that identify a sender.  Big-endian on the wire; layout from
// the client's own parser, 0x4f1a40.
struct Header {
	uint16_t seq         = 0;
	bool     seqstart    = false; // opens a new connection
	bool     closing     = false; // the client is ending, or has ended, this one
	bool     has_arsp    = false;
	uint16_t arsp        = 0;     // highest of our ARQs it has received
	bool     has_arq     = false;
	uint16_t arq         = 0;
	bool     has_update  = false; // a 0xf320 position update
	uint16_t update_spawn_id = 0;
};

// `size` includes the trailing CRC, which the caller has already checked.
inline bool ParseHeader(const uint8_t* data, int size, Header& h)
{
	const int end = size - 4;
	if (end < 4) return false;
	const auto be16 = [&](int at) {
		return static_cast<uint16_t>((data[at] << 8) | data[at + 1]);
	};

	const uint8_t hdr0 = data[0];
	const uint8_t hdr1 = data[1];

	h          = Header{};
	h.seq      = be16(2);
	h.seqstart = (hdr0 & 0x20) != 0;
	h.closing  = (hdr0 & (0x80 | 0x40 | 0x04)) != 0;

	int o = 4;
	if (hdr1 & 0x04) {
		if (o + 2 > end) return false;
		h.has_arsp = true;
		h.arsp     = be16(o);
		o += 2;
	} else if (hdr1 & 0x08) {
		o += 2; // the base of an ack mask, not a cumulative ack
	}
	o += hdr1 >> 4; // ack mask bytes

	if (hdr0 & 0x02) {
		if (o + 2 > end) return false;
		h.has_arq = true;
		h.arq     = be16(o);
		o += 2;
	}
	if (o > end) return false;
	if (hdr0 & 0x08) return true; // fragment: nothing more we need

	if (hdr0 & 0x10) o += h.has_arq ? 2 : 1; // ASQ

	// opcode, then the first field of the update: spawn id, little-endian
	if (o + 4 <= end && be16(o) == 0xf320) {
		h.has_update      = true;
		h.update_spawn_id = static_cast<uint16_t>(data[o + 2] | (data[o + 3] << 8));
	}
	return true;
}

// What a session remembers of its client.
struct Peer {
	bool     have_seq  = false;
	uint16_t last_seq  = 0;     // newest SEQ received
	bool     have_arq  = false;
	uint16_t last_arq  = 0;     // last client ARQ received
	uint16_t acked_arq = 0;     // highest ARSP received
	uint16_t next_arq  = 0;     // the ARQ our next reliable packet will use
	uint16_t spawn_id  = 0;     // the player's spawn id on this client's wire
	uint64_t silent_ms = 0;     // time since its last datagram
};

// Is `h` the next thing `p`'s client would have sent?  Every counter present has
// to fit; all differences are 16-bit signed, so they survive a wrap.
inline bool Continues(const Header& h, const Peer& p)
{
	if (h.seqstart || h.closing) return false;
	if (!p.have_seq || p.silent_ms < kQuietMs) return false;

	const int ahead = static_cast<int16_t>(h.seq - p.last_seq);
	if (ahead <= 0) return false;

	const auto seq_limit = [&](uint64_t per_second) {
		return static_cast<int>(std::min(kMaxSeqAhead, kSeqSlack + p.silent_ms * per_second / 1000));
	};

	bool counters_fit = false;
	if (h.has_arsp) {
		const int newly_acked = static_cast<int16_t>(h.arsp - p.acked_arq);
		const int last_sent   = static_cast<int16_t>(p.next_arq - 1 - p.acked_arq);
		if (newly_acked < 0 || newly_acked > last_sent) return false;
		counters_fit = true;
	}
	if (h.has_arq && p.have_arq) {
		const int distance = static_cast<int16_t>(h.arq - p.last_arq);
		if (distance < -kMaxArqDistance || distance > kMaxArqDistance) return false;
		counters_fit = true;
	}
	if (counters_fit) return ahead <= seq_limit(kMaxSeqPerSecond);

	// Only SEQ to go on.  0xf320 is never reliable (0x4e1c45), so this is all a
	// player who is just walking ever sends.  The spawn id is no secret, so SEQ
	// has to be close.  It is: a client with reliable packets waiting burns
	// through SEQ much faster, but then one of those follows within moments.
	return h.has_update && h.update_spawn_id == p.spawn_id &&
	       ahead <= seq_limit(kIdleSeqPerSecond);
}

} // namespace TrilogyRebind

#endif // EQEMU_ZONE_TRILOGY_REBIND_H
