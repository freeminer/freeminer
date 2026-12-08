// SPDX-License-Identifier: GPL-3.0-or-later
// Included by node_visuals.cpp after its tile-loading helpers.

static void fillOpaqueFarTile(NodeVisuals &visuals, u8 index, const TileDef &definition,
		const TileDef &overlay, TileAttribContext context, MaterialType material,
		const GetShaderCallback &shader, IShaderSource *shdsrc, NodeDrawType drawtype,
		bool leaf)
{
	if (!visuals.fm_far_tiles)
		visuals.fm_far_tiles = std::make_unique<TileLayer[]>(6);
	auto &far_tile = visuals.fm_far_tiles[index];
	auto static_shader = [&](MaterialType type, bool array_texture) {
		ShaderFeatures features;
		features.array_texture = array_texture;
		return shdsrc->getShader("nodes_shader", type, drawtype, features);
	};
	const GetShaderCallback opaque_shader = [&](bool array_texture) {
		return static_shader(TILE_MATERIAL_OPAQUE, array_texture);
	};
	fillTileAttribs(&far_tile, context, visuals.tiles[index],
			farmesh::opaqueFarTileDef(definition), leaf ? TILE_MATERIAL_OPAQUE : material,
			leaf ? opaque_shader : shader);
	far_tile.need_polygon_offset = visuals.tiles[index].layers[0].need_polygon_offset;
	if (leaf && !overlay.name.empty()) {
		if (!visuals.fm_far_leaf_overlays)
			visuals.fm_far_leaf_overlays = std::make_unique<TileLayer[]>(6);
		const auto overlay_material =
				material == TILE_MATERIAL_WAVING_LEAVES ||
								material == TILE_MATERIAL_WAVING_PLANTS
						? TILE_MATERIAL_BASIC
						: material_type_with_alpha(material);
		const GetShaderCallback overlay_shader = [&](bool array_texture) {
			return static_shader(overlay_material, array_texture);
		};
		TileDef overlay_def = overlay;
		overlay_def.backface_culling = definition.backface_culling;
		fillTileAttribs(&visuals.fm_far_leaf_overlays[index], context,
				visuals.tiles[index], overlay_def, overlay_material, overlay_shader);
	}
}
