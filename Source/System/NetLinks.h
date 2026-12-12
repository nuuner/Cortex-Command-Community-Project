#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct sockaddr_in;

namespace RTE {
	namespace NetLobbyServer { struct Reply; }

	enum class Route { Direct, Host, Relay };

	/// Ordered delivery between logical peers. One owner pumps an unconnected UDP socket.
	class NetLinks {
	public:
		using Clock = std::chrono::steady_clock;
		enum class Channel : uint8_t { Input, Control, Recovery };
		static constexpr size_t c_Window = 64; //!< Per peer, direction and channel.

		struct Packet {
			int slot;
			std::string payload;
			Clock::time_point received = Clock::now();
		};

		/// Takes ownership of a NetSocket::OpenUDP socket. Without one, only queues and the decoder operate.
		explicit NetLinks(int localSlot = 0, int ownedSocket = -1);
		~NetLinks();
		NetLinks(NetLinks&&) noexcept;
		NetLinks& operator=(NetLinks&&) noexcept;

		/// Session is the guest's nonzero identifier on both ends. Match zero denotes the lobby.
		bool Bind(int slot, const sockaddr_in& endpoint, uint64_t session, uint64_t match = 0, uint32_t epoch = 0);
		/// Guest pairs carry input only. A matching P1 link supplies the forwarding path.
		bool BindPair(int slot, uint64_t session, uint64_t match, uint32_t epoch);
		/// Direct candidates must echo a scoped challenge before carrying data.
		bool AddPath(int slot, Route path, const sockaddr_in& endpoint);
		/// Only proven addresses are candidates. Never advertise the relay endpoint.
		const sockaddr_in* DirectEndpoint(int slot) const;
		void RemovePairs();
		/// Bind or add the service endpoint first. Only this slot uses these credentials.
		bool SetRelay(int slot, std::string_view token, std::string_view key);
		/// The lobby authenticates admission, the mesh authenticates pair scope.
		void SetService(const sockaddr_in& endpoint, bool forceRelay);
		bool HasService() const;
		void AddOffer(int slot, const NetLobbyServer::Reply& offer);
		bool TakeOffer(uint64_t revision, NetLobbyServer::Reply& offer);
		bool IsRelayed(int slot) const;
		void Unbind(int slot);
		/// Retry the final host removal notice up to a short deadline, then revoke the session.
		void Dismiss(int slot);
		/// A change discards pending messages and resets sequence numbers on every affected link.
		void SetScope(uint64_t match, uint32_t epoch);
		/// Guests may accept the first release from P1 only after validating a rebuild.
		void ExpectRelease(uint32_t epoch);
		/// The final epoch of each match belongs to its returned lobby.
		static constexpr uint32_t c_ReturnEpoch = UINT32_MAX;
		void ExpectReturn();
		bool AwaitingRelease() const;
		uint64_t Heartbeats() const;
		Clock::time_point LastHeard(int slot) const;
		/// Recent round-trip time of the selected path. Zero until measured.
		double RTTMS(int slot) const;
		/// Start counting at the handoff from the lobby. Scope changes during recovery keep the counters.
		void ResetTraffic();
		/// UDP payload accepted by the sender, including retries and the relay envelope.
		uint64_t DatagramsSent() const;
		uint64_t BytesSent() const;
		size_t MaxWireBytes() const;
		struct Traffic {
			uint64_t datagrams = 0;
			uint64_t inputs = 0;
			uint64_t bytes = 0;
		};
		Traffic SentVia(int slot, Route path) const;

		/// False for an invalid message or full send window. Pump sends queued traffic and retries gaps.
		bool Send(int slot, std::string_view payload) { return Send(slot, payload, Channel::Input); }
		bool Send(int slot, std::string_view payload, Channel channel);
		/// Optional nonblocking datagram sender for network simulation. Return false on local failure.
		using Sender = std::function<bool(int socket, const sockaddr_in& endpoint, std::string_view wire)>;
		void SetSender(Sender sender);
		/// Local tests observe each transmitted input piece, including retries and overlap.
		using InputObserver = std::function<void(int, Route, uint32_t, uint8_t, bool, bool)>;
		void ObserveInput(InputObserver observer, bool switchDuringBurst);
		void Pump();
		/// The lobby multiplexes discovery and introductions on this same socket.
		int Socket() const;
		bool AcceptFrom(const sockaddr_in& source, std::string_view wire);
		void Flush();
		/// Allow P1 to switch to the agreed match with its first load command.
		void ExpectMatch(uint64_t match);
		std::chrono::milliseconds LongestSilence() const;
		/// Decode one datagram after endpoint lookup. Only Take yields complete, ordered messages.
		bool Accept(int slot, std::string_view wire);
		std::optional<Packet> Take();
		std::optional<Packet> Take(Channel channel);

	private:
		bool Receive(int slot, Route path, std::string_view wire);
		struct State;
		std::unique_ptr<State> m_State;
		std::optional<Packet> TakeNext(std::optional<Channel> channel);
	};
} // namespace RTE
