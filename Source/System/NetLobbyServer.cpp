#include "NetLobbyServer.h"

#include "SettingsMan.h"
#include "NetFragments.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>

namespace RTE::NetLobbyServer {

	namespace {
		constexpr size_t c_MaxDatagram = NetFragments::c_MaxDatagramSize;
		constexpr size_t c_MaxGames = 40;
		constexpr size_t c_NameMax = 32;
		constexpr size_t c_TitleMax = 64;
		constexpr size_t c_VersionMax = 32;

		/// Printable ASCII only, trimmed of spaces, cut to max bytes.
		std::string Clean(std::string_view text, size_t max) {
			std::string kept;
			for (char c : text) {
				if (c >= ' ' && c <= '~') {
					kept += c;
				}
			}
			size_t first = kept.find_first_not_of(' ');
			if (first == std::string::npos) {
				return "";
			}
			kept = kept.substr(first, max);
			kept.erase(kept.find_last_not_of(' ') + 1);
			return kept;
		}

		bool IsHex16(std::string_view text) {
			return text.size() == 16 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
		}

		bool ReadID(std::string_view text, uint64_t& id) {
			return IsHex16(text) && std::from_chars(text.data(), text.data() + text.size(), id, 16).ec == std::errc{} && id != 0;
		}

		/// Reads a whole decimal number within [0, max].
		template <class T> bool ReadNumber(std::string_view text, uint64_t max, T& out) {
			T value = 0;
			auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
			if (text.empty() || error != std::errc() || end != text.data() + text.size() || value > max || text.front() < '0' || text.front() > '9') {
				return false;
			}
			out = value;
			return true;
		}

		/// "a.b.c.d:port" with a unicast address and a port from 1 to 65535.
		bool ReadAddress(std::string_view text, sockaddr_in& out) {
			unsigned octets[4];
			unsigned port = 0;
			size_t at = 0;
			for (int i = 0; i < 4; ++i) {
				size_t stop = text.find(i < 3 ? '.' : ':', at);
				if (stop == std::string_view::npos || !ReadNumber(text.substr(at, stop - at), 255, octets[i])) {
					return false;
				}
				at = stop + 1;
			}
			if (!ReadNumber(text.substr(at), 65535, port) || port == 0 || octets[0] == 0 || octets[0] >= 224) {
				return false;
			}
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_port = htons(static_cast<unsigned short>(port));
			unsigned char bytes[4] = {static_cast<unsigned char>(octets[0]), static_cast<unsigned char>(octets[1]), static_cast<unsigned char>(octets[2]), static_cast<unsigned char>(octets[3])};
			std::memcpy(&address.sin_addr, bytes, 4);
			out = address;
			return true;
		}

		std::string AddressText(const sockaddr_in& address) {
			unsigned char bytes[4];
			std::memcpy(bytes, &address.sin_addr, 4);
			return std::to_string(bytes[0]) + "." + std::to_string(bytes[1]) + "." + std::to_string(bytes[2]) + "." + std::to_string(bytes[3]) + ":" + std::to_string(ntohs(address.sin_port));
		}

		std::string Padded(std::string message, size_t size) {
			if (message.size() < size) {
				message.resize(size, ' ');
			}
			return message;
		}
	}

	bool IsServerMessage(std::string_view datagram) {
		return datagram.starts_with(c_Magic);
	}

	std::string CleanCode(std::string_view typed) {
		std::string code;
		for (char c : typed) {
			if (c == ' ') {
				continue;
			}
			code += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
		}
		bool valid = code.size() == 6 && std::all_of(code.begin(), code.end(), [](char c) { return c_CodeAlphabet.find(c) != std::string_view::npos; });
		return valid ? code : "";
	}

	Reply Parse(std::string_view datagram) {
		Reply none;
		if (datagram.size() > c_MaxDatagram || !IsServerMessage(datagram)) {
			return none;
		}
		std::vector<std::string_view> lines;
		for (size_t at = c_Magic.size();;) {
			size_t stop = datagram.find('\n', at);
			lines.push_back(datagram.substr(at, stop == std::string_view::npos ? std::string_view::npos : stop - at));
			if (stop == std::string_view::npos) {
				break;
			}
			at = stop + 1;
		}
		std::string_view verb = lines[0];
		size_t fields = lines.size() - 1;
		auto field = [&lines](size_t index) { return lines[index + 1]; };
		Reply reply;
		if (verb == "youare" && fields == 1) {
			reply.What = Reply::Kind::YouAre;
			if (!ReadAddress(field(0), reply.Public)) {
				return none;
			}
		} else if (verb == "expired" && fields == 3) {
			reply.What = Reply::Kind::Expired;
			reply.Secret = std::string(field(0));
			reply.Token = std::string(field(1));
			if (!IsHex16(reply.Secret) || !IsHex16(reply.Token) || !ReadNumber(field(2), UINT64_MAX, reply.Revision) || !reply.Revision) {
				return none;
			}
		} else if (verb == "hosted" && fields == 3) {
			reply.What = Reply::Kind::Hosted;
			reply.Code = CleanCode(field(0));
			reply.Secret = std::string(field(1));
			if (reply.Code.empty() || !IsHex16(reply.Secret) || !ReadNumber(field(2), UINT64_MAX, reply.Revision)) {
				return none;
			}
		} else if (verb == "games" && fields >= 2 && (fields - 2) % 7 == 0 && (fields - 2) / 7 <= c_MaxGames) {
			reply.What = Reply::Kind::Games;
			unsigned page = 0;
			if (!ReadNumber(field(0), 65535, page) || (field(1) != "0" && field(1) != "1")) {
				return none;
			}
			reply.Page = static_cast<int>(page);
			reply.More = field(1) == "1";
			for (size_t at = 2; at < fields; at += 7) {
				ListedGame game;
				game.Code = CleanCode(field(at));
				game.Name = SettingsMan::PlayerNameSafe(field(at + 1));
				game.Activity = Clean(field(at + 2), c_TitleMax);
				game.Scene = Clean(field(at + 3), c_TitleMax);
				if (game.Code.empty() || (field(at + 4) != "0" && field(at + 4) != "1")) {
					return none;
				}
				game.Full = field(at + 4) == "1";
				unsigned occupied = 0, capacity = 0;
				if (!ReadNumber(field(at + 5), 4, occupied) || !ReadNumber(field(at + 6), 4, capacity) ||
				    !occupied || capacity < 2 || occupied > capacity || (occupied == capacity && !game.Full)) {
					return none;
				}
				game.Occupied = static_cast<int>(occupied);
				game.Capacity = static_cast<int>(capacity);
				reply.Games.push_back(std::move(game));
			}
		} else if (verb == "pair" && fields == 8) {
			if (!ReadID(field(0), reply.Match) || !ReadNumber(field(1), UINT64_MAX, reply.Revision) || !reply.Revision ||
			    !ReadID(field(2), reply.PairID) || field(3).size() != 1 || !ReadNumber(field(3), 3, reply.PeerSlot) || !reply.PeerSlot ||
			    !IsHex16(field(4)) || !IsHex16(field(5)) || !ReadAddress(field(6), reply.Public) || !ReadAddress(field(7), reply.LAN)) {
				return none;
			}
			reply.What = Reply::Kind::Pair;
			reply.Token = field(4);
			reply.Key = field(5);
		} else if (verb == "peer" && fields == 7) {
			reply.What = Reply::Kind::Peer;
			if (field(0) != "host" && field(0) != "joiner") {
				return none;
			}
			reply.AsHost = field(0) == "host";
			reply.Code = CleanCode(field(1));
			reply.Token = std::string(field(2));
			reply.Key = std::string(field(3));
			reply.Name = SettingsMan::PlayerNameSafe(field(6));
			if (reply.Code.empty() || !IsHex16(reply.Token) || !IsHex16(reply.Key) || !ReadAddress(field(4), reply.Public) || !ReadAddress(field(5), reply.LAN)) {
				return none;
			}
		} else if ((verb == "nogame" || verb == "full" || verb == "mismatch") && fields == 1) {
			reply.What = verb == "full" ? Reply::Kind::Full : verb == "mismatch" ? Reply::Kind::Mismatch : Reply::Kind::NoGame;
			reply.Code = CleanCode(field(0));
			if (reply.Code.empty()) {
				return none;
			}
		} else if ((verb == "relayasked" || verb == "relayed") && fields == 1) {
			reply.What = verb == "relayed" ? Reply::Kind::Relayed : Reply::Kind::RelayAsked;
			reply.Token = std::string(field(0));
			if (!IsHex16(reply.Token)) {
				return none;
			}
		} else {
			return none;
		}
		return reply;
	}

	std::string Host(const std::string& secret, bool isPublic, const std::string& version, const std::string& name, const std::string& activity, const std::string& scene, const sockaddr_in& lan, uint64_t revision, const Admission& admission) {
		auto tokens = [](const std::vector<std::string>& list) {
			std::string result;
			for (const auto& token: list) {
				if (!result.empty()) {
					result += ',';
				}
				result += token;
			}
			return result.empty() ? "-" : result;
		};
		std::string message = std::string(c_Magic) + "host\n" + secret + (isPublic ? "\npublic\n" : "\nprivate\n") + Clean(version, c_VersionMax) + "\n" + Clean(name, c_NameMax) + "\n" + Clean(activity, c_TitleMax) + "\n" + Clean(scene, c_TitleMax) + "\n" + (admission.Full ? "1\n" : "0\n");
		message += std::to_string(1 + admission.Accepted.size()) + "\n" + std::to_string(admission.Capacity) + "\n" + AddressText(lan) + "\n" + std::to_string(revision);
		message += "\n" + tokens(admission.Accepted) + "\n" + tokens(admission.Released);
		return Padded(std::move(message), 64);
	}

	std::string Disband(const std::string& secret, uint64_t revision) {
		return Padded(std::string(c_Magic) + "disband\n" + secret + "\n" + std::to_string(revision), 64);
	}

	std::string Unhost(const std::string& secret, uint64_t revision) {
		return Padded(std::string(c_Magic) + "unhost\n" + secret + "\n" + std::to_string(revision), 64);
	}

	std::string List(const std::string& version, int page) {
		return Padded(std::string(c_Magic) + "list\n" + Clean(version, c_VersionMax) + "\n" + std::to_string(std::clamp(page, 0, 65535)), c_MaxDatagram);
	}

	std::string Join(const std::string& code, const sockaddr_in& lan, const std::string& version) {
		return Padded(std::string(c_Magic) + "join\n" + code + "\n" + AddressText(lan) + "\n" + Clean(version, c_VersionMax), 300);
	}

	std::string Pairs(std::string_view secret, uint64_t revision, uint64_t match, const std::array<std::string, 4>& tokens, const std::array<uint64_t, 3>& pairIDs) {
		if (!IsHex16(secret) || !revision || !tokens[0].empty()) {
			return {};
		}
		std::string message = std::format("{}pairs\n{}\n{}\n{:016x}", c_Magic, secret, revision, match);
		for (size_t slot = 1; slot < tokens.size(); ++slot) {
			const auto& token = tokens[slot];
			if (!token.empty() && (!match || !IsHex16(token) || std::ranges::count(tokens, token) != 1)) {
				return {};
			}
			message += token.empty() ? "\n-" : "\n" + token;
		}
		size_t index = 0;
		for (size_t a = 1; a < tokens.size(); ++a) {
			for (size_t b = a + 1; b < tokens.size(); ++b) {
				const uint64_t id = pairIDs[index++];
				const bool present = !tokens[a].empty() && !tokens[b].empty();
				if (present != (id != 0) || (id && std::ranges::count(pairIDs, id) != 1)) {
					return {};
				}
				message += present ? std::format("\n{:016x}", id) : "\n-";
			}
		}
		// One request covers up to six endpoint notices, two per guest pair.
		return Padded(std::move(message), c_MaxDatagram);
	}

	std::string RelayHeader(std::string_view token, std::string_view key) {
		static_assert(c_DataPrefix.size() + 2 * 17 == NetFragments::c_RelayHeaderBytes);
		if (!IsHex16(token) || !IsHex16(key)) {
			return {};
		}
		return std::string(c_DataPrefix) + std::string(token) + "\n" + std::string(key) + "\n";
	}

	std::string Relay(const std::string& key) {
		return Padded(std::string(c_Magic) + "relay\n" + key, 64);
	}
}
