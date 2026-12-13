#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct BITMAP;

namespace RTE::TerrainSync {
	using Layers = std::array<BITMAP*, 3>; // Material, foreground, background.
	struct Layer {
		bool present{};
		int width{};
		int height{};
		uint64_t hash{};
		bool operator==(const Layer&) const = default;
	};
	using Descriptor = std::array<Layer, 3>;
	Descriptor Measure(Layers layers, int slice = -1);
	std::vector<uint64_t> Tiles(Layers layers);
	std::string Encode(Layers layers, std::span<const uint32_t> indices);
	bool Apply(Layers layers, std::string_view bytes);
	// Recovery appends one group for each team's fog after terrain.
	using Groups = std::span<const Layers>;
	std::string Layout(Groups groups);
	std::vector<uint64_t> Tiles(Groups groups);
	std::string Encode(Groups groups, std::span<const uint32_t> indices);
	bool Apply(Groups groups, std::string_view bytes, uint32_t& count);
	// A hash batch fits in one recovery reply (one flag per tile).
	// Its raw pixel response is at most 512 * 3 * 64 * 64 bytes plus headers.
	inline constexpr size_t c_LaunchBatch = 512;
	std::string LaunchScope(uint64_t match, int epoch, int guest);
	std::string LaunchDigest(Layers layers, uint64_t state);
	std::string LaunchHashes(std::span<const uint64_t> hashes, size_t offset);
	bool Compatible(std::string_view local, std::string_view remote);

	class LaunchGuest {
	public:
		LaunchGuest(Layers layers, const std::string& scope, const std::string& initial):
		    m_Layers(layers), m_Scope(scope), m_Initial(initial) {}
		std::string Answer(std::string_view request, uint64_t state);
		bool Verified() const { return m_Verified; }
		size_t Received() const { return m_Received; }
	private:
		Layers m_Layers;
		std::string m_Scope, m_Initial, m_Target;
		std::vector<uint64_t> m_Hashes;
		std::vector<uint32_t> m_Wanted;
		size_t m_Offset = 0;
		size_t m_Received = 0;
		bool m_Verified = false;
	};

	bool CheckDoorCosts();
	bool Check();
}
