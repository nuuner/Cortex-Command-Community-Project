#include "RebuildPacket.h"

#include "SceneLayer.h"

#include <zlib.h>

#include <cstring>
#include <limits>
#include <iostream>

using namespace RTE;

namespace {
	constexpr char c_Magic[4] = {'C', 'C', 'R', 'B'};
	constexpr uint32_t c_Version = 1;
	constexpr uint32_t c_MaxLayers = 16;
	constexpr size_t c_MaxLayerName = 16;
	constexpr size_t c_HeaderRoom = 4096; //!< Room for the fields before the text: at most 16 layers of 25 bytes, plus 16.

	void AppendUInt32(std::string& out, uint32_t value) {
		for (int byte = 0; byte < 4; ++byte) {
			out.push_back(static_cast<char>((value >> (8 * byte)) & 0xFF));
		}
	}

	// Reads little-endian fields from the inflated container, and fails once anything would read past its end.
	struct FieldReader {
		std::string_view data;
		size_t position = 0;

		bool Bytes(size_t count, std::string_view& out) {
			if (count > data.size() - position) {
				return false;
			}
			out = data.substr(position, count);
			position += count;
			return true;
		}

		bool UInt32(uint32_t& out) {
			std::string_view bytes;
			if (!Bytes(4, bytes)) {
				return false;
			}
			out = 0;
			for (int byte = 0; byte < 4; ++byte) {
				out |= static_cast<uint32_t>(static_cast<unsigned char>(bytes[byte])) << (8 * byte);
			}
			return true;
		}
	};
} // namespace

std::string RebuildPacket::Pack(std::string_view gameText, const std::vector<Layer>& layers) {
	std::string raw(c_Magic, sizeof(c_Magic));
	AppendUInt32(raw, c_Version);
	AppendUInt32(raw, static_cast<uint32_t>(gameText.size()));
	AppendUInt32(raw, static_cast<uint32_t>(layers.size()));
	for (const Layer& layer: layers) {
		raw.push_back(static_cast<char>(layer.name.size()));
		raw += layer.name;
		AppendUInt32(raw, static_cast<uint32_t>(layer.width));
		AppendUInt32(raw, static_cast<uint32_t>(layer.height));
	}
	raw += gameText;
	for (const Layer& layer: layers) {
		raw += layer.pixels;
	}
	uLongf packedSize = compressBound(static_cast<uLong>(raw.size()));
	std::string packed(packedSize, '\0');
	// Level 3 is zlib's highest fast-mode setting. Snapshots block play until delivery.
	if (compress2(reinterpret_cast<Bytef*>(packed.data()), &packedSize, reinterpret_cast<const Bytef*>(raw.data()), static_cast<uLong>(raw.size()), 3) != Z_OK) {
		return "";
	}
	packed.resize(packedSize);
	return packed;
}

bool RebuildPacket::Unpack(std::string_view packed, const std::vector<Layer>& expected, size_t maxTextSize, std::string& gameText, std::vector<Layer>& layers) {
	size_t room = c_HeaderRoom + maxTextSize;
	for (const Layer& layer: expected) {
		room += static_cast<size_t>(layer.width) * static_cast<size_t>(layer.height);
	}
	if (room > std::numeric_limits<uLong>::max() || packed.size() > std::numeric_limits<uLong>::max()) {
		return false;
	}
	std::string raw(room, '\0');
	uLongf rawSize = static_cast<uLongf>(room);
	// Z_BUF_ERROR when it would inflate past the room, Z_DATA_ERROR when it isn't zlib or is cut short.
	uLong consumed = static_cast<uLong>(packed.size());
	if (uncompress2(reinterpret_cast<Bytef*>(raw.data()), &rawSize, reinterpret_cast<const Bytef*>(packed.data()), &consumed) != Z_OK || consumed != packed.size()) {
		return false;
	}
	FieldReader fields{std::string_view(raw.data(), rawSize)};
	std::string_view magic;
	uint32_t version = 0;
	uint32_t textSize = 0;
	uint32_t layerCount = 0;
	if (!fields.Bytes(sizeof(c_Magic), magic) || magic != std::string_view(c_Magic, sizeof(c_Magic)) || !fields.UInt32(version) || version != c_Version || !fields.UInt32(textSize) || textSize > maxTextSize || !fields.UInt32(layerCount) || layerCount > c_MaxLayers || layerCount != expected.size()) {
		return false;
	}
	std::vector<Layer> unpacked(layerCount);
	for (uint32_t index = 0; index < layerCount; ++index) {
		std::string_view nameLength;
		std::string_view name;
		uint32_t width = 0;
		uint32_t height = 0;
		if (!fields.Bytes(1, nameLength) || static_cast<unsigned char>(nameLength[0]) < 1 || static_cast<unsigned char>(nameLength[0]) > c_MaxLayerName || !fields.Bytes(static_cast<unsigned char>(nameLength[0]), name) || !fields.UInt32(width) || !fields.UInt32(height)) {
			return false;
		}
		const Layer& wanted = expected[index];
		if (name != wanted.name || static_cast<int64_t>(width) != wanted.width || static_cast<int64_t>(height) != wanted.height) {
			return false;
		}
		unpacked[index].name = name;
		unpacked[index].width = wanted.width;
		unpacked[index].height = wanted.height;
	}
	std::string_view text;
	if (!fields.Bytes(textSize, text)) {
		return false;
	}
	for (Layer& layer: unpacked) {
		std::string_view pixels;
		if (!fields.Bytes(static_cast<size_t>(layer.width) * static_cast<size_t>(layer.height), pixels)) {
			return false;
		}
		layer.pixels = pixels;
	}
	if (fields.position != fields.data.size()) {
		return false;
	}
	gameText = text;
	layers = std::move(unpacked);
	return true;
}

std::vector<RebuildPacket::Layer> RebuildPacket::FromSceneLayers(const std::vector<SceneLayerInfo>& infos) {
	std::vector<Layer> layers;
	layers.reserve(infos.size());
	for (const SceneLayerInfo& info: infos) {
		const BITMAP* bitmap = info.bitmap.get();
		RTEAssert(bitmap && bitmap_color_depth(const_cast<BITMAP*>(bitmap)) == 8, "A scene layer to rebuild from isn't an 8-bit bitmap!");
		Layer& layer = layers.emplace_back(Layer{info.name, bitmap->w, bitmap->h, {}});
		layer.pixels.reserve(static_cast<size_t>(bitmap->w) * bitmap->h);
		for (int y = 0; y < bitmap->h; ++y) {
			layer.pixels.append(reinterpret_cast<const char*>(bitmap->line[y]), bitmap->w);
		}
	}
	return layers;
}

std::vector<SceneLayerInfo> RebuildPacket::ToSceneLayers(std::vector<Layer>&& layers) {
	std::vector<SceneLayerInfo> infos;
	infos.reserve(layers.size());
	for (Layer& layer: layers) {
		BITMAP* bitmap = create_bitmap_ex(8, layer.width, layer.height);
		for (int y = 0; y < layer.height; ++y) {
			std::memcpy(bitmap->line[y], layer.pixels.data() + static_cast<size_t>(y) * layer.width, layer.width);
		}
		infos.emplace_back(std::move(layer.name), std::unique_ptr<BITMAP>(bitmap));
	}
	layers.clear();
	return infos;
}

bool RebuildPacket::Check() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};
	auto deflate = [](const std::string& raw) {
		uLongf size = compressBound(static_cast<uLong>(raw.size()));
		std::string packed(size, '\0');
		compress2(reinterpret_cast<Bytef*>(packed.data()), &size, reinterpret_cast<const Bytef*>(raw.data()), static_cast<uLong>(raw.size()), Z_BEST_SPEED);
		packed.resize(size);
		return packed;
	};
	auto inflate = [](const std::string& packed) {
		uLongf size = 1024 * 1024;
		std::string raw(size, '\0');
		if (uncompress(reinterpret_cast<Bytef*>(raw.data()), &size, reinterpret_cast<const Bytef*>(packed.data()), static_cast<uLong>(packed.size())) != Z_OK) {
			return std::string();
		}
		raw.resize(size);
		return raw;
	};

	const std::string text = "Activity = GAScripted\n";
	const std::vector<Layer> layers = {{"Mat", 3, 2, "abcdef"}, {"FG", 3, 2, "ghijkl"}, {"BG", 3, 2, "mnopqr"}};
	std::string outText;
	std::vector<Layer> outLayers;
	const std::string packed = Pack(text, layers);
	expect("rebuild round trip", Unpack(packed, layers, 1024, outText, outLayers) && outText == text && outLayers.size() == 3 && outLayers[0].pixels == layers[0].pixels && outLayers[1].pixels == layers[1].pixels && outLayers[2].pixels == layers[2].pixels);
	expect("rebuild extra compressed bytes", !Unpack(packed + "x", layers, 1024, outText, outLayers));
	expect("rebuild cut short", !Unpack(packed.substr(0, packed.empty() ? 0 : packed.size() - 1), layers, 1024, outText, outLayers));
	expect("rebuild not zlib", !Unpack("not zlib", layers, 1024, outText, outLayers));
	expect("rebuild text over the cap", !Unpack(packed, layers, text.size() - 1, outText, outLayers));
	expect("rebuild layer count", !Unpack(packed, {layers[0]}, 1024, outText, outLayers));
	expect("rebuild wider layer", !Unpack(packed, {layers[0], {"FG", 4, 2, ""}, layers[2]}, 1024, outText, outLayers));
	expect("rebuild renamed layer", !Unpack(packed, {layers[0], {"BG", 3, 2, ""}, layers[2]}, 1024, outText, outLayers));
	const std::string inflated = inflate(packed);
	expect("rebuild inflates", inflated.size() > 8);
	expect("rebuild byte left over", !Unpack(deflate(inflated + "x"), layers, 1024, outText, outLayers));
	if (inflated.size() > 8) {
		std::string otherMagic = inflated;
		otherMagic.replace(0, 4, "CCRX");
		expect("rebuild magic", !Unpack(deflate(otherMagic), layers, 1024, outText, outLayers));
		std::string otherVersion = inflated;
		const uint32_t version = 2;
		std::memcpy(otherVersion.data() + 4, &version, sizeof(version));
		expect("rebuild version", !Unpack(deflate(otherVersion), layers, 1024, outText, outLayers));
	}
	expect("rebuild inflates past the buffer", !Unpack(deflate(std::string(64 * 1024 * 1024, '\0')), layers, 1024, outText, outLayers));
	return allPassed;
}
