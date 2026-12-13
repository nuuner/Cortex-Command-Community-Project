#include "TerrainSync.h"

#include "DeterminismChecker.h"
#include "allegro.h"
#include "RebuildPacket.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>

namespace RTE::TerrainSync {
	Descriptor Measure(Layers layers, int slice) {
		Descriptor result{};
		if (slice < -1 || slice >= 60) {
			return result;
		}
		for (size_t i = 0; i < layers.size(); ++i) {
			if (auto* bitmap = layers[i]) {
				const int64_t total = int64_t(bitmap->w) * bitmap->h;
				const int64_t end = slice < 0 ? total : total * (slice + 1) / 60;
				StateHasher hash;
				for (int64_t pos = slice < 0 ? 0 : total * slice / 60; pos < end;) {
					const int x = static_cast<int>(pos % bitmap->w);
					const auto length = std::min<int64_t>(bitmap->w - x, end - pos);
					hash.AddBytes(bitmap->line[pos / bitmap->w] + x, length);
					pos += length;
				}
				result[i] = {true, bitmap->w, bitmap->h, hash.GetHash()};
			}
		}
		return result;
	}

	namespace {
		constexpr int c_TileSize = 64;

		// Each group uses a single tile grid. Fog teams have their own grids
		// following terrain, and absent layers occupy no pixel bytes.
		template <typename Row>
		uint32_t ForEachTile(Groups groups, Row row) {
			uint32_t tile = 0;
			for (auto layers: groups) {
				int width = 0, height = 0;
				for (auto* bitmap: layers) {
					if (bitmap) {
						width = std::max(width, bitmap->w);
						height = std::max(height, bitmap->h);
					}
				}
				for (int y = 0; y < height; y += c_TileSize) {
					for (int x = 0; x < width; x += c_TileSize, ++tile) {
						for (auto* bitmap: layers) {
							if (bitmap && x < bitmap->w) {
								for (int j = y; j < std::min(y + c_TileSize, bitmap->h); ++j) {
									row(tile, bitmap->line[j] + x, std::min(c_TileSize, bitmap->w - x));
								}
							}
						}
					}
				}
			}
			return tile;
		}

		void Append(std::string& bytes, uint32_t value) {
			for (int i = 0; i < 4; ++i) {
				bytes.push_back(static_cast<char>(value >> (8 * i)));
			}
		}

		uint32_t Read(std::string_view& bytes) {
			uint32_t value = 0;
			for (int i = 0; i < 4; ++i) {
				value |= uint32_t(static_cast<unsigned char>(bytes[i])) << (8 * i);
			}
			bytes.remove_prefix(4);
			return value;
		}

		bool Sorted(std::span<const uint32_t> indices) {
			return std::adjacent_find(indices.begin(), indices.end(), std::greater_equal<>()) == indices.end();
		}
	}

	std::string Layout(Groups groups) {
		std::string bytes;
		for (auto layers: groups) {
			for (auto* bitmap: layers) {
				Append(bytes, bitmap ? bitmap->w : 0);
				Append(bytes, bitmap ? bitmap->h : 0);
			}
		}
		return bytes;
	}

	std::vector<uint64_t> Tiles(Groups groups) {
		std::vector<uint64_t> hashes;
		StateHasher hash;
		ForEachTile(groups, [&](uint32_t tile, unsigned char* pixels, size_t length) {
			if (tile == hashes.size()) {
				hashes.push_back(0);
				hash = {};
			}
			hash.AddBytes(pixels, length);
			hashes.back() = hash.GetHash();
		});
		return hashes;
	}

	std::string Encode(Groups groups, std::span<const uint32_t> indices) {
		if (!Sorted(indices)) {
			return {};
		}
		auto bytes = Layout(groups);
		Append(bytes, static_cast<uint32_t>(indices.size()));
		for (auto index: indices) {
			Append(bytes, index);
		}
		auto total = ForEachTile(groups, [&](uint32_t tile, unsigned char* pixels, size_t length) {
			if (!indices.empty() && indices.front() < tile) {
				indices = indices.subspan(1);
			}
			if (!indices.empty() && indices.front() == tile) {
				bytes.append(reinterpret_cast<const char*>(pixels), length);
			}
		});
		return !indices.empty() && indices.back() >= total ? std::string{} : bytes;
	}

	bool Apply(Groups groups, std::string_view bytes, uint32_t& count) {
		const auto layout = Layout(groups);
		if (!bytes.starts_with(layout) || bytes.size() < layout.size() + 4) {
			return false;
		}
		bytes.remove_prefix(layout.size());
		const auto requested = Read(bytes);
		// Only local dimensions control work and storage. The payload is raw
		// clipped rows, so there is no peer-controlled decompression.
		std::vector<size_t> sizes;
		ForEachTile(groups, [&](uint32_t tile, unsigned char*, size_t length) {
			sizes.resize(tile + 1);
			sizes[tile] += length;
		});
		if (requested > sizes.size() || requested > bytes.size() / 4) {
			return false;
		}
		std::vector<uint32_t> indices(requested);
		size_t required = 0;
		for (auto& index: indices) {
			index = Read(bytes);
			if (index >= sizes.size()) {
				return false;
			}
			required += sizes[index];
		}
		if (!Sorted(indices) || required != bytes.size()) {
			return false;
		}
		size_t next = 0;
		ForEachTile(groups, [&](uint32_t tile, unsigned char* pixels, size_t length) {
			if (next < indices.size() && indices[next] < tile) {
				++next;
			}
			if (next < indices.size() && indices[next] == tile) {
				std::memcpy(pixels, bytes.data(), length);
				bytes.remove_prefix(length);
			}
		});
		count = requested;
		return true;
	}

	std::vector<uint64_t> Tiles(Layers layers) {
		return Tiles(Groups(&layers, 1));
	}

	std::string Encode(Layers layers, std::span<const uint32_t> indices) {
		return Encode(Groups(&layers, 1), indices);
	}

	bool Apply(Layers layers, std::string_view bytes) {
		uint32_t count;
		return Apply(Groups(&layers, 1), bytes, count);
	}

	bool Check() {
		// Different row padding catches both flat scans and writes past a clipped edge.
		std::vector<std::unique_ptr<BITMAP, decltype(&destroy_bitmap)>> storage;
		auto makeLayers = [&](unsigned char padding) {
			Layers layers;
			for (auto& bitmap: layers) {
				bitmap = create_bitmap_ex(8, 72, 67);
				storage.emplace_back(bitmap, destroy_bitmap);
				bitmap->w = 65;
				for (int y = 0; y < 67; ++y) {
					std::memset(bitmap->line[y], 0, 65);
					std::memset(bitmap->line[y] + 65, padding, 7);
				}
			}
			return layers;
		};
		auto source = makeLayers(1);
		auto copy = makeLayers(2);
		for (int i = 0; i < 3; ++i) {
			const auto before = Measure(copy);
			if (before != Measure(source) || !before[i].present || before[i].width != 65 || before[i].height != 67) {
				return false;
			}
			source[i]->line[66][64] = 9;
			int changedSlices = 0;
			int visitedPixels = 0;
			for (int slice = 0; slice < 60; ++slice) {
				auto part = Measure(source, slice);
				changedSlices += part != Measure(copy, slice);
				StateHasher reference;
				for (int j = 65 * 67 * slice / 60; j < 65 * 67 * (slice + 1) / 60; ++j) {
					reference.Add(source[i]->line[j / 65][j % 65]);
					++visitedPixels;
				}
				if (part[i].hash != reference.GetHash()) {
					return false;
				}
			}
			auto tiles = Tiles(source);
			auto original = Tiles(copy);
			std::vector<uint32_t> changed;
			if (tiles.size() != 4 || original.size() != 4) {
				return false;
			}
			for (uint32_t j = 0; j < 4; ++j) {
				if (tiles[j] != original[j]) {
					changed.push_back(j);
				}
			}
			if (changedSlices != 1 || visitedPixels != 65 * 67 || changed.size() != 1 || changed.front() != 3) {
				return false;
			}
			auto packet = Encode(source, changed);
			// Layout, count, sorted IDs, then exactly three bytes per layer for tile 3.
			if (packet.size() != 24 + 4 + 4 + 9) {
				return false;
			}
			auto duplicate = Encode(source, std::array<uint32_t, 2>{0, 3});
			duplicate[32] = 0;
			auto outside = packet;
			outside[28] = 4;
			auto oversized = packet;
			oversized[24] = 5;
			auto incompatible = packet;
			incompatible[0] = 66;
			for (const auto& invalid: {packet.substr(0, packet.size() - 1), packet + "!", duplicate, outside, oversized, incompatible}) {
				if (Apply(copy, invalid) || Measure(copy) != before) {
					return false;
				}
			}
			if (!Apply(copy, packet) || Measure(copy) != Measure(source)) {
				return false;
			}
			for (auto bitmap: copy) {
				for (int y = 0; y < 67; ++y) {
					if (!std::all_of(bitmap->line[y] + 65, bitmap->line[y] + 72, [](unsigned char p) { return p == 2; })) {
						return false;
					}
				}
			}
		}
		if (!CheckDoorCosts()) {
			std::cerr << "Terrain check failed: team two saw redrawn door material over damaged pixels." << std::endl;
			return false;
		}
		if (!RebuildPacket::Check()) {
			return false;
		}
		std::cout << "Terrain comparison and repair checks passed." << std::endl;
		return true;
	}
}
