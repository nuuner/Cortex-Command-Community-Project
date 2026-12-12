#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "NetSocket.h"

namespace RTE {

	/// The messages the game exchanges with a lobby server (wire format "CCO2 "): formats the requests and reads the replies, and touches no socket. What Parse is given is from the network, so it never throws and never reads past the datagram.
	namespace NetLobbyServer {

		constexpr std::string_view c_Magic = "CCO2 ";
		constexpr std::string_view c_CodeAlphabet = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";

		/// A game as the server lists it.
		struct ListedGame {
			std::string Code, Name, Activity, Scene;
			bool Full = false;
			int Occupied = 0;
			int Capacity = 0;
		};

		struct Admission {
			bool Full;
			int Capacity;
			std::vector<std::string> Accepted;
			std::vector<std::string> Released;
		};

		/// What the server answered.
		struct Reply {
			enum class Kind { None, YouAre, Hosted, Expired, Games, Peer, NoGame, Mismatch, Full, RelayAsked, Relayed } What = Kind::None;
			std::string Code; //!< Hosted, NoGame, Mismatch, Full, Peer (the game the notice is about).
			bool AsHost = false; //!< Peer: whether this machine is the host of that game in the notice, or the one joining it.
			uint64_t Revision = 0;
			std::string Secret; //!< Hosted, Expired.
			std::string Token; //!< Peer, Expired, RelayAsked, Relayed. The session's name, the same for both machines; goes in L hello.
			std::string Key; //!< Peer. This machine's own key for asking for the relay; never sent to the other player.
			sockaddr_in Public{}; //!< Peer, YouAre.
			sockaddr_in LAN{}; //!< Peer.
			std::string Name; //!< Peer.
			int Page = 0; //!< Games.
			bool More = false; //!< Games.
			std::vector<ListedGame> Games;
		};

		/// @return Whether the datagram starts with c_Magic.
		bool IsServerMessage(std::string_view datagram);

		/// Reads a server's reply. Names are cut to 32 bytes, Activity and Scene to 64, printable ASCII only; at most 40 games.
		/// @return The reply, or Kind::None for anything malformed or longer than 1,200 bytes.
		Reply Parse(std::string_view datagram);

		/// @return The code in upper case with spaces taken out, or "" unless it is six characters of c_CodeAlphabet.
		std::string CleanCode(std::string_view typed);

		/// The requests. Each is padded with spaces (which the server ignores), so that a reply is never larger than what asked for it.
		/// @param secret "-" the first time, else the 16 hex characters of the Hosted reply.
		std::string Host(const std::string& secret, bool isPublic, const std::string& version, const std::string& name, const std::string& activity, const std::string& scene, const sockaddr_in& lan, uint64_t revision, const Admission& admission); // At least 64 bytes.
		std::string Disband(const std::string& secret, uint64_t revision);
		std::string Unhost(const std::string& secret, uint64_t revision); // At least 64 bytes.
		std::string List(const std::string& version, int page); // 1,200 bytes.
		std::string Join(const std::string& code, const sockaddr_in& lan, const std::string& version); // 300 bytes.
		/// The exact data prefix on the service link, or empty for invalid identifiers.
		std::string RelayHeader(std::string_view token, std::string_view key);
		std::string Relay(const std::string& key); // 64 bytes; the key from this machine's own Peer reply.
	}
}
