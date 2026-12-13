#include "TerrainSync.h"

#include "DeterminismChecker.h"
#include "allegro.h"
#include "RebuildPacket.h"

#include <algorithm>
#include <bit>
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
				// Four independent XXH64 rounds keep large slices off the serial
				// byte-at-a-time path. Read only whole stripes within each row,
				// then feed its short tail and the ordered accumulators to FNV.
				constexpr uint64_t prime1 = 11400714785074694791ULL;
				constexpr uint64_t prime2 = 14029467366897019727ULL;
				std::array<uint64_t, 4> lanes{prime1 + prime2, prime2, 0, 0 - prime1};
				StateHasher hash;
				for (int64_t pos = slice < 0 ? 0 : total * slice / 60; pos < end;) {
					const int x = static_cast<int>(pos % bitmap->w);
					const auto length = std::min<int64_t>(bitmap->w - x, end - pos);
					const auto* pixels = bitmap->line[pos / bitmap->w] + x;
					size_t remaining = length;
					while (remaining >= sizeof(lanes)) {
						for (auto& lane: lanes) {
							uint64_t word;
							std::memcpy(&word, pixels, sizeof(word));
							lane = std::rotl(lane + word * prime2, 31) * prime1;
							pixels += sizeof(word);
						}
						remaining -= sizeof(lanes);
					}
					hash.AddBytes(pixels, remaining);
					pos += length;
				}
				for (auto lane: lanes) {
					hash.Add(lane);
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

	std::string LaunchScope(uint64_t match, int epoch, int guest) {
		return "T " + std::to_string(match) + " " + std::to_string(epoch) + " " + std::to_string(guest) + " ";
	}

	std::string LaunchDigest(Layers layers, uint64_t state) {
		auto bytes = Layout(Groups(&layers, 1));
		bytes.append(reinterpret_cast<const char*>(&state), sizeof(state));
		for (const auto& layer: Measure(layers)) {
			bytes.append(reinterpret_cast<const char*>(&layer.hash), sizeof(layer.hash));
		}
		return bytes;
	}

	bool Compatible(std::string_view local, std::string_view remote) {
		constexpr size_t prefix = 3 * 8 + sizeof(uint64_t); // Layout and non-terrain state.
		return local.size() == prefix + 3 * sizeof(uint64_t) && remote.size() == local.size() &&
		       remote.substr(0, prefix) == local.substr(0, prefix);
	}

	std::string LaunchHashes(std::span<const uint64_t> hashes, size_t offset) {
		std::string bytes = "H";
		Append(bytes, static_cast<uint32_t>(offset));
		auto batch = hashes.subspan(offset, std::min(c_LaunchBatch, hashes.size() - offset));
		bytes.append(reinterpret_cast<const char*>(batch.data()), batch.size_bytes());
		return bytes;
	}

	std::string LaunchGuest::Answer(std::string_view request, uint64_t state) {
		if (m_Verified || !request.starts_with(m_Scope) || request.size() <= m_Scope.size()) {
			return {};
		}
		const char kind = request[m_Scope.size()];
		request.remove_prefix(m_Scope.size() + 1);
		if (m_Target.empty()) {
			if (kind != 'D' || !Compatible(m_Initial, request)) {
				return {};
			}
			m_Target = request;
			if (m_Target != m_Initial) {
				m_Hashes = Tiles(m_Layers);
			}
			return m_Scope + "D" + m_Initial;
		}
		if (!m_Wanted.empty()) {
			// Reject even a valid tile if this batch didn't request it.
			auto header = Layout(Groups(&m_Layers, 1));
			Append(header, static_cast<uint32_t>(m_Wanted.size()));
			for (auto tile: m_Wanted) {
				Append(header, tile);
			}
			if (kind != 'P' || !request.starts_with(header) || !Apply(m_Layers, request)) {
				return {};
			}
			m_Received += m_Wanted.size();
			m_Wanted.clear();
			return m_Scope + "P";
		}
		if (m_Offset < m_Hashes.size()) {
			const auto count = std::min(c_LaunchBatch, m_Hashes.size() - m_Offset);
			if (kind != 'H' || request.size() != 4 + count * sizeof(uint64_t) || Read(request) != m_Offset) {
				return {};
			}
			std::string reply = m_Scope + "H";
			for (size_t i = 0; i < count; ++i, ++m_Offset) {
				uint64_t hash;
				std::memcpy(&hash, request.data(), sizeof(hash));
				request.remove_prefix(sizeof(hash));
				bool different = hash != m_Hashes[m_Offset];
				reply += different ? '1' : '0';
				if (different) {
					m_Wanted.push_back(static_cast<uint32_t>(m_Offset));
				}
			}
			return reply;
		}
		if ((kind != 'F' && (kind != 'V' || m_Received)) || request != m_Target || LaunchDigest(m_Layers, state) != m_Target) {
			return {};
		}
		m_Verified = true;
		return m_Scope + "V" + m_Target;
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
		// Moving a repeated pattern one stripe must change the digest.
		std::memset(copy[0]->line[0], 0x55, 32);
		auto firstStripe = Measure(copy, 0);
		std::memset(copy[0]->line[0], 0, 32);
		std::memset(copy[0]->line[0] + 32, 0x55, 32);
		if (Measure(copy, 0) == firstStripe) {
			return false;
		}
		std::memset(copy[0]->line[0] + 32, 0, 32);
		// A stale request, a different sender or a premature verify cannot
		// open the barrier. A failed final check cannot become an ACK.
		const auto scope = LaunchScope(42, 0, 2);
		const auto initial = LaunchDigest(source, 77);
		for (auto bad: {LaunchScope(41, 0, 2) + "D" + initial, LaunchScope(42, 1, 2) + "D" + initial,
		                LaunchScope(42, 0, 1) + "D" + initial, scope + "V" + initial, scope + "D" + LaunchDigest(source, 78)}) {
			LaunchGuest guest(copy, scope, initial);
			if (!guest.Answer(bad, 77).empty() || guest.Verified()) {
				return false;
			}
		}
		auto wrongLayout = source;
		wrongLayout[2] = nullptr;
		LaunchGuest guest(copy, scope, initial);
		if (!guest.Answer(scope + "D" + LaunchDigest(wrongLayout, 77), 77).empty()) {
			return false;
		}
		LaunchGuest changed(copy, scope, initial);
		if (changed.Answer(scope + "D" + initial, 77) != scope + "D" + initial) {
			return false;
		}
		copy[1]->line[66][64] ^= 1;
		if (!changed.Answer(scope + "V" + initial, 77).empty() || changed.Verified()) {
			return false;
		}
		copy[1]->line[66][64] ^= 1;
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
				// Exercise every position, including unaligned starts, repeated
				// zero words, high bits and the one-byte tail of each full row.
				for (int j = 65 * 67 * slice / 60; j < 65 * 67 * (slice + 1) / 60; ++j) {
					auto& pixel = source[i]->line[j / 65][j % 65];
					pixel ^= 0x80;
					const auto changed = Measure(source, slice);
					pixel ^= 0x80;
					if (part[i] == changed[i]) {
						return false;
					}
					++visitedPixels;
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
			// Keep the exact payload size for each invalid ID sequence so that
			// removing the ordering check would let both packets through.
			auto descending = Encode(source, std::array<uint32_t, 2>{0, 3});
			std::swap(descending[28], descending[32]);
			auto duplicate = packet;
			duplicate[24] = 2;
			duplicate.insert(32, packet, 28, 4);
			duplicate.append(packet, 32);
			auto outside = packet;
			outside[28] = 4;
			auto oversized = packet;
			oversized[24] = 5;
			auto incompatible = packet;
			incompatible[0] = 66;
			for (const auto& invalid: {packet.substr(0, packet.size() - 1), packet + "!", duplicate, descending, outside, oversized, incompatible}) {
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
