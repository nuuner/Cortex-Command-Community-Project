#pragma once

/// The socket calls that Windows makes differently, for NetLobby and NetLockstep. Sockets are kept as ints on every platform, since Windows' socket handles fit in one.
/// Include this after every other header, so that what Windows' headers define can't rename anything in the game's.

#include <vector>

#ifdef _WIN32
// Sockets need none of Windows' drawing and windowing, which clash with Allegro's BITMAP, raylib's Rectangle and names like GetClassName.
#ifndef NOGDI
#define NOGDI
#endif
#ifndef NOUSER
#define NOUSER
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <process.h> // For getpid, which NetLockstep names its files for reloading with.
#else
#include <arpa/inet.h>
#include <cerrno>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace RTE::NetSocket {
	/// Opens a UDP socket.
	/// @return The socket, or -1 if one couldn't be opened.
	inline int OpenUDP() {
#ifdef _WIN32
		// Windows has to have its sockets started before any is opened, or the computer's name is asked for, which only happens once one is open.
		static const bool started = [] {
			WSADATA data;
			return WSAStartup(MAKEWORD(2, 2), &data) == 0;
		}();
		if (!started) {
			return -1;
		}
#endif
		int opened = static_cast<int>(socket(AF_INET, SOCK_DGRAM, 0));
#ifdef _WIN32
		// Windows has no MSG_DONTWAIT, so its sockets never wait instead, and whatever has to wait for a message does so with WaitToReceive.
		u_long doNotWait = 1;
		if (opened >= 0) {
			ioctlsocket(opened, FIONBIO, &doNotWait);
		}
#endif
		return opened;
	}

	/// Sets one of a socket's options that take a number, like SO_RCVBUF.
	/// @param socketToSet The socket to set the option for.
	/// @param option The option to set.
	/// @param value What to set it to.
	inline void Set(int socketToSet, int option, int value) {
		// Windows takes the value as chars.
		setsockopt(socketToSet, SOL_SOCKET, option, reinterpret_cast<const char*>(&value), sizeof(value));
	}

	/// Gets one of a socket's options that are a number, like SO_RCVBUF.
	/// @param socketToGet The socket to get the option of.
	/// @param option The option to get.
	/// @return What it is set to, or 0 if that couldn't be found out.
	inline int Get(int socketToGet, int option) {
		int value = 0;
		socklen_t size = sizeof(value);
		getsockopt(socketToGet, SOL_SOCKET, option, reinterpret_cast<char*>(&value), &size);
		return value;
	}

	/// Turns on one of a socket's options that are either on or off, like SO_BROADCAST.
	/// @param socketToSet The socket to turn the option on for.
	/// @param option The option to turn on.
	inline void Enable(int socketToSet, int option) { Set(socketToSet, option, 1); }

	/// Closes a socket if it is open, and marks it closed.
	/// @param socketToClose The socket to close. Set to -1.
	inline void Close(int& socketToClose) {
		if (socketToClose >= 0) {
#ifdef _WIN32
			closesocket(socketToClose);
#else
			close(socketToClose);
#endif
			socketToClose = -1;
		}
	}

	/// Waits until a message has come in on a socket, or for so long.
	/// @param socketToWaitOn The socket to wait on.
	/// @param timeoutMS How long to wait at most, or -1 to wait for as long as it takes.
	/// @return Whether a message came in.
	inline bool WaitToReceive(int socketToWaitOn, int timeoutMS) {
#ifdef _WIN32
		WSAPOLLFD pollInfo{static_cast<SOCKET>(socketToWaitOn), POLLRDNORM, 0};
		return WSAPoll(&pollInfo, 1, timeoutMS) > 0;
#else
		pollfd pollInfo{socketToWaitOn, POLLIN, 0};
		return poll(&pollInfo, 1, timeoutMS) > 0;
#endif
	}

	/// Takes the next message that has come in on a socket, without waiting for one.
	/// @param socketToReceiveOn The socket to take the message from.
	/// @param buffer Where to put the message.
	/// @param bufferSize How big the buffer is.
	/// @param sender Where to put the address that the message came from, or nullptr for a socket that is connected to just the one.
	/// @param senderSize How big the sender address is. Set to the size of the address that was put there.
	/// @return How long the message is, or -1 if there was none or it couldn't be taken.
	inline int ReceiveNow(int socketToReceiveOn, char* buffer, size_t bufferSize, sockaddr* sender = nullptr, socklen_t* senderSize = nullptr) {
#ifdef _WIN32
		return recvfrom(socketToReceiveOn, buffer, static_cast<int>(bufferSize), 0, sender, senderSize);
#else
		return static_cast<int>(recvfrom(socketToReceiveOn, buffer, bufferSize, MSG_DONTWAIT, sender, senderSize));
#endif
	}

	/// Gets whether the last send or receive that failed did so because the other machine turned the message away, as one does when nothing is listening on its port anymore.
	/// @return Whether the message was turned away.
	inline bool WasRefused() {
#ifdef _WIN32
		return WSAGetLastError() == WSAECONNRESET;
#else
		return errno == ECONNREFUSED;
#endif
	}

	/// Gets the broadcast address of each network that this machine is on.
	/// @param anySocket An open socket, which Windows is asked through.
	/// @return The broadcast addresses.
	inline std::vector<in_addr> GetBroadcastAddresses(int anySocket) {
		std::vector<in_addr> addresses;
#ifdef _WIN32
		// shortcut: up to 64 networks. With more, Windows lists none, and games are announced on this machine alone. Ask Windows for the size first if that ever happens.
		INTERFACE_INFO networks[64];
		DWORD size = 0;
		if (WSAIoctl(anySocket, SIO_GET_INTERFACE_LIST, nullptr, 0, networks, sizeof(networks), &size, nullptr, nullptr) == 0) {
			for (DWORD index = 0; index < size / sizeof(INTERFACE_INFO); ++index) {
				const INTERFACE_INFO& network = networks[index];
				if ((network.iiFlags & IFF_BROADCAST) && !(network.iiFlags & IFF_LOOPBACK)) {
					// Windows gives every network's broadcast address as 255.255.255.255, so it is worked out from the address and the mask.
					in_addr broadcast = network.iiAddress.AddressIn.sin_addr;
					broadcast.s_addr |= ~network.iiNetmask.AddressIn.sin_addr.s_addr;
					addresses.push_back(broadcast);
				}
			}
		}
#else
		ifaddrs* networks = nullptr;
		if (getifaddrs(&networks) != 0) {
			return addresses;
		}
		for (ifaddrs* network = networks; network; network = network->ifa_next) {
			if (network->ifa_addr && network->ifa_addr->sa_family == AF_INET && (network->ifa_flags & IFF_BROADCAST) && network->ifa_broadaddr) {
				addresses.push_back(reinterpret_cast<sockaddr_in*>(network->ifa_broadaddr)->sin_addr);
			}
		}
		freeifaddrs(networks);
#endif
		return addresses;
	}
} // namespace RTE::NetSocket
