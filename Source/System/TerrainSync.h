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
	bool CheckDoorCosts();
	bool Check();
}
