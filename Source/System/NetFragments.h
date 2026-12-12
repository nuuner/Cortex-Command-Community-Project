#pragma once

#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace RTE {

	/// Keeps every datagram the game sends within c_MaxDatagramSize: a longer message goes as numbered pieces and is put back together by the receiver. What arrives is from the other machine, so nothing in it sizes memory beyond c_MaxPieces datagrams.
	namespace NetFragments {

		constexpr size_t c_MaxDatagramSize = 1200; //!< The longest UDP payload the game sends, in bytes.
		constexpr size_t c_MaxPieces = 16; //!< The most pieces a message is taken in. 16 x 1,150 covers the 9 KB a message gets to.
		constexpr size_t c_PieceBytes = 1150; //!< How much of the message a piece carries. The rest of the datagram is the piece's header, which is 19 bytes at most.
		constexpr size_t c_RelayHeaderBytes = 44; //!< CCO2 data, token and key, each newline-terminated.
		constexpr size_t c_ForwardHeaderBytes = 12; //!< One-hop mark and the session on the host leg.
		constexpr size_t c_LinkHeaderBytes = 37; //!< See NetLinks for the fixed-width fields.
		constexpr size_t c_LinkPieceBytes = c_MaxDatagramSize - c_RelayHeaderBytes - c_ForwardHeaderBytes - c_LinkHeaderBytes;
		constexpr std::string_view c_PieceMark = "F ";

		/// The id for the next message sent from this process, over every sender. A receiver drops pieces whose id is not newer than the last it delivered, so whatever shares a socket has to share one counter.
		inline uint32_t NextMessageID() {
			static std::atomic<uint32_t> s_LastID{0};
			return ++s_LastID;
		}

		/// Splits a message into datagrams of at most c_MaxDatagramSize. One that fits is returned as it is.
		/// A piece is "F <id> <index> <count>\n" followed by its bytes. A message longer than c_MaxPieces pieces gives nothing.
		/// @param message The message.
		/// @param id The number that tells the pieces of this message from those of another.
		/// @return The datagrams to send.
		inline std::vector<std::string> Split(std::string_view message, uint32_t id) {
			if (message.size() <= c_MaxDatagramSize) {
				return {std::string(message)};
			}
			size_t count = (message.size() + c_PieceBytes - 1) / c_PieceBytes;
			if (count > c_MaxPieces) {
				return {};
			}
			std::vector<std::string> pieces;
			for (size_t index = 0; index < count; ++index) {
				std::string piece = std::string(c_PieceMark) + std::to_string(id) + " " + std::to_string(index) + " " + std::to_string(count) + "\n";
				piece += message.substr(index * c_PieceBytes, c_PieceBytes);
				pieces.push_back(std::move(piece));
			}
			return pieces;
		}

		/// Puts pieces back together. One message at a time: a piece with a newer id (serial number order) drops what was being gathered; older pieces are dropped.
		class Joiner {

		public:
			/// Takes a datagram.
			/// @param datagram What came in.
			/// @return The whole message once it is there; the datagram itself if it isn't a piece; nothing otherwise.
			std::optional<std::string> Take(std::string_view datagram) {
				if (!datagram.starts_with(c_PieceMark)) {
					return std::string(datagram);
				}
				if (datagram.size() > c_MaxDatagramSize) {
					return std::nullopt;
				}
				std::string_view rest = datagram.substr(c_PieceMark.size());
				uint32_t id = 0;
				size_t index = 0;
				size_t count = 0;
				if (!ParseNumber(rest, id, ' ') || !ParseNumber(rest, index, ' ') || !ParseNumber(rest, count, '\n')) {
					return std::nullopt;
				}
				if (count == 0 || count > c_MaxPieces || index >= count || rest.empty()) {
					return std::nullopt;
				}
				// Ids are serial numbers: older than the last one delivered or than the one being gathered is late and dropped.
				if (m_HasDelivered && static_cast<int32_t>(id - m_DeliveredId) <= 0) {
					return std::nullopt;
				}
				if (m_Count != 0 && static_cast<int32_t>(id - m_Id) < 0) {
					return std::nullopt;
				}
				if (m_Count == 0 || id != m_Id) {
					m_Id = id;
					m_Count = count;
					m_Have = 0;
					m_Pieces.assign(count, std::string());
				}
				if (count != m_Count || !m_Pieces[index].empty()) {
					return std::nullopt;
				}
				m_Pieces[index] = std::string(rest);
				if (++m_Have < m_Count) {
					return std::nullopt;
				}
				std::string whole;
				for (const std::string& piece: m_Pieces) {
					whole += piece;
				}
				m_HasDelivered = true;
				m_DeliveredId = m_Id;
				m_Count = 0;
				m_Pieces.clear();
				return whole;
			}

			/// Forgets what was being gathered and what was delivered.
			void Clear() {
				m_Count = 0;
				m_Have = 0;
				m_Pieces.clear();
				m_HasDelivered = false;
			}

		private:
			/// Reads a number off the front of the text and the separator after it.
			template <typename T> static bool ParseNumber(std::string_view& text, T& number, char separator) {
				auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
				if (error != std::errc() || end == text.data() + text.size() || *end != separator) {
					return false;
				}
				text.remove_prefix(static_cast<size_t>(end - text.data()) + 1);
				return true;
			}

			uint32_t m_Id = 0; //!< The id of the message being gathered.
			size_t m_Count = 0; //!< How many pieces it has, or 0 if none is being gathered.
			std::vector<std::string> m_Pieces; //!< The pieces in so far, at their index; an empty one is not in.
			size_t m_Have = 0; //!< How many pieces are in.
			bool m_HasDelivered = false; //!< Whether a message has been delivered yet.
			uint32_t m_DeliveredId = 0; //!< The id of the last message delivered, so its late pieces are dropped.
		};
	}
}
