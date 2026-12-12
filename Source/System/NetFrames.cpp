#include "NetFrames.h"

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

bool NetFrames::Submit(int slot, Tick tick, Lines lines) {
	if (!Occupied(m_Active, slot) || m_Next < 0 || !ValidTick(tick) || tick < m_Next || tick - m_Next >= c_Window || !Fits(lines)) {
		return false;
	}
	auto& pending = m_Pending[tick][slot];
	if (pending) {
		return *pending == lines;
	}
	pending = std::move(lines);
	return true;
}

void NetFrames::ResetPending() {
	m_Pending.clear();
	m_Decision.reset();
	m_Received = 0;
}

void NetFrames::Remove(int slot) {
	if (slot == 0 || !Occupied(m_Active, slot)) {
		return;
	}
	m_Active = static_cast<Mask>(m_Active & ~(1 << slot));
	m_Removed |= 1 << slot;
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
	Frame frame{m_Next, m_Active, m_Removed, {}};
	for (int slot = 0; slot < 4; ++slot) {
		if (auto& input = next->second[slot]) {
			frame.inputs[slot] = std::move(*input);
		}
	}
	m_Pending.erase(next);
	m_Removed = 0;
	++m_Next;
	return frame;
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
