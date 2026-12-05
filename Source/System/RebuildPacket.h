#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	struct SceneLayerInfo;

	/// The container a lockstep rebuild travels in: the game's text and the terrain layers, deflated. The receiver knows from its own scene which layers to expect and how big, so nothing in it can make the receiver allocate more than that.
	namespace RebuildPacket {

		/// One terrain layer, one byte per pixel.
		struct Layer {
			std::string name; //!< The layer's name, as SceneLayerInfo names it.
			int width = 0; //!< The width in pixels.
			int height = 0; //!< The height in pixels.
			std::string pixels; //!< width * height bytes, row by row.
		};

		/// Packs a game's text and layers.
		/// @param gameText The game, as a save writes it.
		/// @param layers The layers.
		/// @return The deflated container.
		std::string Pack(std::string_view gameText, const std::vector<Layer>& layers);

		/// Unpacks a container from the other machine.
		/// @param packed The deflated container.
		/// @param expected The layers this machine has. Only their names and sizes count.
		/// @param maxTextSize The longest text taken.
		/// @param gameText Set to the game's text.
		/// @param layers Set to the layers.
		/// @return Whether it unpacked, with exactly the layers expected and no bytes left over or missing.
		bool Unpack(std::string_view packed, const std::vector<Layer>& expected, size_t maxTextSize, std::string& gameText, std::vector<Layer>& layers);

		/// Copies the scene's layers out of their bitmaps.
		/// @param infos The layers, all 8-bit.
		/// @return The copies.
		std::vector<Layer> FromSceneLayers(const std::vector<SceneLayerInfo>& infos);

		/// Turns layers back into 8-bit bitmaps.
		/// @param layers The layers, which are emptied.
		/// @return The bitmaps.
		std::vector<SceneLayerInfo> ToSceneLayers(std::vector<Layer>&& layers);

		/// Checks that Unpack refuses a container that is cut short, oversized or not as expected, for -check-security.
		/// @return Whether all the cases passed.
		bool Check();
	} // namespace RebuildPacket
} // namespace RTE
