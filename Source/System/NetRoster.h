#pragma once

#include "NetLobby.h"

namespace RTE {

	enum class MatchAction { Pause, Resume, Leave, End, Restart, Kick };

	/// Host's lobby state. A guest session owns one slot until it leaves.
	class NetRoster {
	public:
		struct Player {
			uint64_t session = 0; //!< Zero is reserved for the host.
			std::string name;
			int device = -1;
			std::string scheme;
			bool compatible = false;
			uint64_t acknowledged = 0;
		};

		NetRoster();

		Mask occupied = 1;
		Mask ready = 0; //!< Guests only. The host confirms by starting.
		uint64_t revision = 1;

		int Join(uint64_t session, int capacity);
		void Leave(int slot);
		bool Ready(uint64_t session, uint64_t revision, bool value);
		int TechOwner(int team) const;
		/// The caller supplies the authenticated sender and the current pause owner (-1 when running).
		bool Allows(int slot, MatchAction action, int pauseOwner, int target) const;
		bool CanStart(const GameActivity& activity) const;
		void ResetReady() { Changed(); }

		/// A public snapshot contains no other player's session credentials.
		std::string Snapshot() const;
		bool ReadSnapshot(const std::string& text);

		const Player& GetPlayer(int slot) const { return m_Players.at(slot); }
		const NetLobby::Setup& GetSetup() const { return m_Setup; }

		/// Host updates the verified slot's controls and agreement, or the shared configuration.
		bool SetPlayer(int slot, const std::string& name, const std::string& scheme, bool compatible);
		bool SetSetup(NetLobby::Setup setup, const GameActivity& activity);

		bool TeamFull(int team, const GameActivity& activity) const;

		/// Guest requests are scoped to the sending session.
		bool RequestTeam(uint64_t session, int team, const GameActivity& activity);
		bool RequestTech(uint64_t session, int team, const std::string& tech, const GameActivity& activity);

	private:
		int GuestSlot(uint64_t session) const;
		void Changed();

		std::array<Player, 4> m_Players;
		NetLobby::Setup m_Setup; //!< Team by slot lives in PlayerTeams.
	};
} // namespace RTE
