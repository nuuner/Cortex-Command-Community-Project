#include "NetFrames.h"

#include "DeterminismChecker.h"
#include "NetFragments.h"

#include <limits>
#include <utility>

using namespace RTE;

namespace {
	constexpr Tick c_Window = 120;
	constexpr size_t c_MaxLines = 1000;
	constexpr size_t c_MaxBytes = 7000;
	// Each record must fit a single NetLinks sequence, even with a length per line.
	static_assert(12 + 2 + 2 * c_MaxLines + c_MaxBytes <= NetFragments::c_MaxPieces * NetFragments::c_LinkPieceBytes);

	bool ValidTick(Tick tick) {
		return tick >= 0 && tick < std::numeric_limits<Tick>::max(); // Next must remain representable.
	}

	bool ValidMasks(Mask active, Mask removed) {
		return (active & 1) && (active | removed) <= 15 && !(active & removed);
	}

	bool Occupied(Mask active, int slot) {
		return slot >= 0 && slot < 4 && (active & (1 << slot));
	}

	bool ValidTiming(const Contribution& input) {
		return input.delay == 0 ? input.slowSlot == -1 : input.delay >= 1 && input.delay <= 30 && input.slowSlot >= -1 && input.slowSlot < 4;
	}

	bool Fits(const Lines& lines) {
		if (lines.size() > c_MaxLines) {
			return false;
		}
		size_t remaining = c_MaxBytes;
		for (const auto& line: lines) {
			if (line.size() > remaining) {
				return false;
			}
			remaining -= line.size();
		}
		return true;
	}

	// Big-endian unsigned integers. I carries a guest tick, D a decision (tick, active,
	// removed), P the same decision plus a slot. I and P end with length-prefixed lines.
	template <typename T> void Append(std::string& record, T number) {
		for (size_t i = sizeof(T); i > 0; --i) {
			record.push_back(static_cast<char>(number >> (8 * (i - 1))));
		}
	}

	template <typename T> bool Read(std::string_view& record, T& number) {
		if (record.size() < sizeof(T)) {
			return false;
		}
		number = 0;
		for (size_t i = 0; i < sizeof(T); ++i) {
			number = (number << 8) | static_cast<uint8_t>(record[i]);
		}
		record.remove_prefix(sizeof(T));
		return true;
	}

	void AppendLines(std::string& record, const Lines& lines) {
		Append(record, static_cast<uint16_t>(lines.size()));
		for (const auto& line: lines) {
			Append(record, static_cast<uint16_t>(line.size()));
			record += line;
		}
	}

	bool ReadLines(std::string_view record, Lines& lines) {
		uint16_t count;
		if (!Read(record, count) || count > c_MaxLines || record.size() < 2U * count || record.size() > 2U * count + c_MaxBytes) {
			return false;
		}
		lines.reserve(count);
		for (size_t i = 0; i < count; ++i) {
			uint16_t length;
			if (!Read(record, length) || length > record.size()) {
				return false;
			}
			lines.emplace_back(record.substr(0, length));
			record.remove_prefix(length);
		}
		return record.empty();
	}
} // namespace

NetFrames::NetFrames(Mask active, Tick first): m_Active(ValidMasks(active, 0) ? active : 0), m_Next(first) {}

// C carries tick, delay, slow slot plus one, and length-prefixed lines.
// NetLinks supplies the bound slot and scopes the record to the current epoch.
std::string NetFrames::Encode(const Contribution& input) {
	if (!ValidTick(input.tick) || !ValidTiming(input) || !Fits(input.lines)) {
		return {};
	}
	std::string record = "C";
	Append<uint64_t>(record, input.tick);
	Append<uint8_t>(record, input.delay);
	Append<uint8_t>(record, input.slowSlot + 1);
	AppendLines(record, input.lines);
	return record;
}

bool NetFrames::Accept(const NetLinks::Packet& packet, Tick* accepted) {
	std::string_view record = packet.payload;
	uint8_t kind, delay, slow;
	uint64_t tick;
	Lines lines;
	if (!Read(record, kind) || kind != 'C' || !Read(record, tick) || tick >= std::numeric_limits<Tick>::max() ||
	    !Read(record, delay) || !Read(record, slow) || !ReadLines(record, lines)) {
		return false;
	}
	if (!Submit(packet.slot, {static_cast<Tick>(tick), std::move(lines), delay, slow - 1})) {
		return false;
	}
	if (accepted) {
		*accepted = static_cast<Tick>(tick);
	}
	return true;
}

bool NetFrames::Submit(int slot, Contribution input) {
	if (!ValidTiming(input) || (slot == 0) != (input.delay != 0)) {
		return false;
	}
	return Queue(slot, std::move(input));
}

bool NetFrames::Submit(int slot, Tick tick, Lines lines) {
	return tick >= m_Next && Queue(slot, {tick, std::move(lines)});
}

bool NetFrames::Queue(int slot, Contribution input) {
	const Tick tick = input.tick;
	if (slot < 0 || slot >= 4 || m_Next < 0 || !ValidTick(tick) || !Fits(input.lines)) {
		return false;
	}
	if (tick < m_Next) {
		if (const auto* frame = Applied(tick)) {
			return Occupied(frame->active, slot) && frame->inputs[slot] == input.lines &&
			       (slot != 0 || (frame->delay == input.delay && frame->slowSlot == input.slowSlot));
		}
		return m_Next - tick > c_Window;
	}
	if (!Occupied(m_Active, slot) || tick - m_Next >= c_Window) {
		return false;
	}
	auto& pending = m_Pending[tick][slot];
	if (pending) {
		return *pending == input;
	}
	pending = std::move(input);
	return true;
}

void NetFrames::ResetPending(uint32_t epoch) {
	m_Epoch = epoch;
	m_Pending.clear();
	m_Decision.reset();
	m_Received = 0;
}

void NetFrames::Remove(int slot, std::string_view reason) {
	if (slot == 0 || !Occupied(m_Active, slot)) {
		return;
	}
	m_Active = static_cast<Mask>(m_Active & ~(1 << slot));
	m_Removed |= 1 << slot;
	m_Reasons[slot] = reason.substr(0, 80);
	for (auto& [tick, inputs]: m_Pending) {
		inputs[slot].reset();
	}
}

std::optional<Frame> NetFrames::Commit() {
	const auto next = m_Pending.find(m_Next);
	if (next == m_Pending.end()) {
		return std::nullopt;
	}
	for (int slot = 0; slot < 4; ++slot) {
		if (Occupied(m_Active, slot) && !next->second[slot]) {
			return std::nullopt;
		}
	}
	const auto& host = *next->second[0];
	Frame frame{m_Next, m_Active, m_Removed, {}, host.delay, host.slowSlot, m_Epoch, std::exchange(m_Reasons, {})};
	for (int slot = 0; slot < 4; ++slot) {
		if (auto& input = next->second[slot]) {
			frame.inputs[slot] = std::move(input->lines);
		}
	}
	m_Pending.erase(next);
	m_Removed = 0;
	++m_Next;
	m_Applied.push_back(frame);
	if (m_Applied.size() > c_Window) {
		m_Applied.pop_front();
	}
	return frame;
}

const Frame* NetFrames::Applied(Tick tick) const {
	if (m_Applied.empty() || tick < m_Applied.front().tick || tick > m_Applied.back().tick) {
		return nullptr;
	}
	return &m_Applied[tick - m_Applied.front().tick];
}

bool NetFrames::Has(int slot, Tick tick) const {
	if (const auto* frame = Applied(tick)) {
		return frame->epoch == m_Epoch && Occupied(frame->active, slot);
	}
	const auto it = m_Pending.find(tick);
	return Occupied(m_Active, slot) && it != m_Pending.end() && it->second[slot].has_value();
}

std::string NetFrames::Record(int slot, Tick tick) const {
	if (!Has(slot, tick)) {
		return {};
	}
	if (const auto* frame = Applied(tick)) {
		return Encode(Contribution{tick, frame->inputs[slot], slot ? 0 : frame->delay, slot ? -1 : frame->slowSlot});
	}
	return Encode(*m_Pending.at(tick)[slot]);
}

uint64_t NetFrames::Digest(const Frame& frame) {
	std::string record;
	Append(record, frame.epoch);
	Append<uint64_t>(record, frame.tick);
	Append(record, frame.active);
	Append(record, frame.removed);
	for (const auto& reason: frame.reasons) {
		Append<uint16_t>(record, reason.size());
		record += reason;
	}
	Append<uint8_t>(record, frame.delay);
	Append<uint8_t>(record, frame.slowSlot + 1);
	for (const auto& lines: frame.inputs) {
		AppendLines(record, lines);
	}
	StateHasher hash;
	hash.Add(record);
	return hash.GetHash();
}

std::string NetFrames::EncodeInput(Tick tick, const Lines& lines) {
	if (!ValidTick(tick) || !Fits(lines)) {
		return {};
	}
	std::string record = "I";
	Append<uint64_t>(record, tick);
	AppendLines(record, lines);
	return record;
}

bool NetFrames::SubmitInput(const NetLinks::Packet& packet, Tick* accepted) {
	std::string_view record = packet.payload;
	if (packet.slot == 0 || !Occupied(m_Active, packet.slot) || !record.starts_with('I')) {
		return false;
	}
	record.remove_prefix(1);
	uint64_t tick;
	Lines lines;
	if (!Read(record, tick) || tick >= std::numeric_limits<Tick>::max() || !ReadLines(record, lines) || !Submit(packet.slot, static_cast<Tick>(tick), std::move(lines))) {
		return false;
	}
	if (accepted) {
		*accepted = static_cast<Tick>(tick);
	}
	return true;
}

std::vector<std::string> NetFrames::Encode(const Frame& frame) {
	if (!ValidTick(frame.tick) || !ValidMasks(frame.active, frame.removed)) {
		return {};
	}
	std::vector<std::string> records{"D"};
	Append<uint64_t>(records.front(), frame.tick);
	Append(records.front(), frame.active);
	Append(records.front(), frame.removed);
	for (int slot = 0; slot < 4; ++slot) {
		const auto& lines = frame.inputs[slot];
		if (!Occupied(frame.active, slot)) {
			if (!lines.empty()) {
				return {};
			}
			continue;
		}
		if (!Fits(lines)) {
			return {};
		}
		auto& part = records.emplace_back(records.front());
		part.front() = 'P';
		Append(part, static_cast<uint8_t>(slot));
		AppendLines(part, lines);
	}
	return records;
}

std::optional<Frame> NetFrames::Receive(std::string_view record) {
	uint8_t kind;
	uint64_t tick;
	Mask active, removed;
	if (!Read(record, kind) || !Read(record, tick) || !ValidTick(m_Next) || tick != static_cast<uint64_t>(m_Next) || !Read(record, active) || !Read(record, removed)) {
		return std::nullopt;
	}
	if (kind == 'D') {
		if (!m_Decision && record.empty() && ValidMasks(active, removed) && (active | removed) == m_Active) {
			m_Decision = Frame{m_Next, active, removed, {}};
		}
		return std::nullopt;
	}
	uint8_t slot;
	if (kind != 'P' || !m_Decision || m_Decision->active != active || m_Decision->removed != removed || !Read(record, slot) || !Occupied(active, slot) || Occupied(m_Received, slot)) {
		return std::nullopt;
	}
	Lines lines;
	if (!ReadLines(record, lines)) {
		return std::nullopt;
	}
	m_Decision->inputs[slot] = std::move(lines);
	m_Received |= 1 << slot;
	if (m_Received != active) {
		return std::nullopt;
	}
	m_Active = active;
	++m_Next;
	m_Received = 0;
	return std::exchange(m_Decision, std::nullopt);
}
