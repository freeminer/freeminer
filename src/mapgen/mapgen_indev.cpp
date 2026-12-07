/*
mapgen_indev.cpp
Copyright (C) 2010-2013 celeron55, Perttu Ahola <celeron55@gmail.com>
*/

/*
This file is part of Freeminer.

Freeminer is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Freeminer  is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Freeminer.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "mapgen_indev.h"
#include "fm_far_noise_shape.h"
// fm: Indev chunk generation
#include "fm_dungeon_layout.h"
#include "dungeongen.h"
#include "mg_decoration.h"
#include "mg_ore.h"
// ===
#include "constants.h"
#include "map.h"
#include "mapgen/mapgen_v6.h"
#include "serverenvironment.h"
#include "servermap.h"
#include "util/numeric.h"
#include "log_types.h"
#include "emerge.h"
#include "environment.h"
#include "settings.h"

#include "mapgen/cavegen.h"

void Mapgen_features::layers_init(EmergeParams *emerge, const Json::Value &paramsj)
{
	const auto &layersj = paramsj["layers"];
	auto *ndef = emerge->ndef;
	auto layer_default_thickness = paramsj.get("layer_default_thickness", 1).asInt();
	auto layer_thickness_multiplier =
			paramsj.get("layer_thickness_multiplier", 1).asInt();
	if (!layersj.empty())
		for (unsigned int i = 0; i < layersj.size(); ++i) {
			if (layersj[i].empty())
				continue;
			const auto &layerj = layersj[i];
			const auto &name = layerj["name"].asString();
			if (name.empty())
				continue;
			auto content = ndef->getId(name);
			if (content == CONTENT_IGNORE)
				continue;

			auto layer = layer_data{content,
					MapNode(content, layerj["param1"].asInt(), layerj["param2"].asInt())};
			layer.height_min =
					layerj.get("y_min",
								  layerj.get("height_min",
												Json::Int64(-MAX_MAP_GENERATION_LIMIT))
										  .asInt())
							.asInt();
			layer.height_max =
					layerj.get("y_max",
								  layerj.get("height_max",
												Json::Int64(+MAX_MAP_GENERATION_LIMIT))
										  .asInt())
							.asInt();
			layer.thickness = layerj.get("thickness", layer_default_thickness).asInt() *
							  layer_thickness_multiplier;

			//layer.name = name; //dev
			layers.emplace_back(layer);
		}
	if (layers.empty())
		infostream << "layers empty, using only default:stone mg_params=" << paramsj
				   << std::endl;
	else
		verbosestream << "layers size=" << layers.size() << std::endl;
}

void Mapgen_features::layers_prepare(const v3pos_t &node_min, const v3pos_t &node_max)
{
	noise_layers->noiseMap3D(node_min.X, node_min.Y - y_oversize_down, node_min.Z);

	noise_layers_width = ((noise_layers->np.offset + noise_layers->np.scale) -
						  (noise_layers->np.offset - noise_layers->np.scale));

	layers_node.clear();
	for (const auto &layer : layers) {
		if (layer.height_max < node_min.Y || layer.height_min > node_max.Y)
			continue;
		for (int i = 0; i < layer.thickness; ++i) {
			layers_node.emplace_back(layer.node);
		}
	}

	if (layers_node.empty()) {
		layers_node.emplace_back(n_stone);
	}
	layers_node_size = layers_node.size();
	//infostream<<"layers_prepare "<<node_min<<" "<< node_max<<" w="<<noise_layers_width<<" sz="<<layers_node_size<<std::endl;
}

MapNode Mapgen_features::layers_get(unsigned int index)
{
	const auto layer_index = rangelim(
			(unsigned int)myround((noise_layers->result[index] / noise_layers_width) *
								  layers_node_size),
			0, layers_node_size - 1);
	//errorstream<<"ls: index="<<index<< " layer_index="<<layer_index<<" off="<<noise_layers->np.offset<<" sc="<<noise_layers->np.scale<<noise_layers_width="<<noise_layers_width<<" layers_node_size="<<layers_node_size<<std::endl;
	return layers_node[layer_index];
}

void Mapgen_features::cave_prepare(
		const v3pos_t &node_min, const v3pos_t &node_max, int max_y)
{
	if (!max_y || node_min.Y > max_y) {
		cave_noise_threshold = 0;
		return;
	}
	noise_cave_indev->noiseMap3D(node_min.X, node_min.Y - y_oversize_down, node_min.Z);
	cave_noise_threshold = 800;
}

Mapgen_features::Mapgen_features(MapgenParams *params, EmergeParams *emerge)
{
	auto ndef = emerge->ndef;
	n_stone = MapNode(ndef->getId("mapgen_stone"));
}

Mapgen_features::~Mapgen_features()
{
	delete noise_layers;
	noise_layers = nullptr;
	delete noise_cave_indev;
	noise_cave_indev = nullptr;
}

MapgenIndev::MapgenIndev(MapgenIndevParams *params, EmergeParams *emerge) :
		MapgenV6(params, emerge), Mapgen_features(params, emerge)
{
	spflags = params->spflags;

	//sp = (MapgenIndevParams *)params->sparams;
	sp = params;

	// Number of elements to skip to get to the next Y coordinate
	this->ystride = csize.X;

	// Number of elements to skip to get to the next Z coordinate
	this->zstride = csize.X * (csize.Y + y_oversize_down + y_oversize_up);

	// Z-stride value for maps oversized for 1-down overgeneration
	//this->zstride_1d = csize.X * (csize.Y + 1);

	// Z-stride value for maps oversized for 1-up 1-down overgeneration
	//this->zstride_1u1d = csize.X * (csize.Y + 2);

	floatland_ymin = params->floatland_ymin;
	floatland_ymax = params->floatland_ymax;
	floatland_taper = params->floatland_taper;
	float_taper_exp = params->float_taper_exp;
	floatland_density = params->floatland_density;
	floatland_ywater = params->floatland_ywater;

	noise_layers = new Noise(&sp->np_layers, seed, csize.X,
			csize.Y + y_oversize_down + y_oversize_up, csize.Z);
	layers_init(emerge, sp->paramsj);

	noise_cave_indev = new Noise(&sp->np_cave_indev, seed, csize.X,
			csize.Y + y_oversize_down + y_oversize_up, csize.Z);

	if (spflags & MGV6_FLOATLANDS) {

		// Allocate floatland noise offset cache
		this->float_offset_cache = new float[csize.Y + 2];

		// 3D noise, 1 up, 1 down overgeneration
		noise_floatland = new Noise(&params->np_floatland, seed, csize.X,
				csize.Y + y_oversize_down + y_oversize_up, csize.Z);
	}
}

MapgenIndev::~MapgenIndev()
{
	if (spflags & MGV6_FLOATLANDS) {
		delete noise_floatland;
		delete[] float_offset_cache;
	}
}

// fm: Indev chunk generation based on MapgenV6::makeChunk
void MapgenIndev::makeChunk(BlockMakeData *data)
{
	// Pre-conditions
	assert(data->vmanip);
	assert(data->nodedef);

	this->generating = true;
	this->vm = data->vmanip;
	this->ndef = data->nodedef;

	// Hack: use minimum block coords for old code that assumes a single block
	v3bpos_t blockpos_min = data->blockpos_min;
	v3bpos_t blockpos_max = data->blockpos_max;

	// Area of central chunk
	node_min = decltype(node_min)::from(blockpos_min * MAP_BLOCKSIZE);
	node_max = decltype(node_max)::from(
			(blockpos_max + v3bpos_t(1, 1, 1)) * MAP_BLOCKSIZE - v3bpos_t(1, 1, 1));

	// Full allocated area
	full_node_min = decltype(full_node_min)::from((blockpos_min - 1) * MAP_BLOCKSIZE);
	full_node_max = decltype(full_node_max)::from(
			(blockpos_max + 2) * MAP_BLOCKSIZE - v3bpos_t(1, 1, 1));

	central_area_size = node_max - node_min + decltype(node_min)(1, 1, 1);
	assert(central_area_size.X == central_area_size.Z);

	// Create a block-specific seed
	blockseed = get_blockseed(data->seed, full_node_min);

	// Make some noise
	calculateNoise();

	// Maximum height of the stone surface and obstacles.
	// This is used to guide the cave generation
	pos_t stone_surface_max_y;

	// Generate general ground level to full area
	stone_surface_max_y = generateGround();

	generateExperimental();

	// Create initial heightmap to limit caves
	updateHeightmap(node_min, node_max);

	const pos_t max_spread_amount = MAP_BLOCKSIZE;
	// Limit dirt flow area by 1 because mud is flowed into neighbors
	decltype(dungeon_ymin) mudflow_minpos = -max_spread_amount + 1;
	decltype(dungeon_ymin) mudflow_maxpos = central_area_size.X + max_spread_amount - 2;

	// Loop this part, it will make stuff look older and newer nicely
	const u32 age_loops = 2;
	for (u32 i_age = 0; i_age < age_loops; i_age++) { // Aging loop
		// Make caves (this code is relatively horrible)
		if (flags & MG_CAVES)
			generateCaves(stone_surface_max_y);

		// Add mud to the central chunk
		addMud();

		// Flow mud away from steep edges
		if (spflags & MGV6_MUDFLOW)
			flowMud(mudflow_minpos, mudflow_maxpos);
	}

	// Update heightmap after mudflow
	updateHeightmap(node_min, node_max);

	// Add dungeons
	if ((flags & MG_DUNGEONS) && stone_surface_max_y >= node_min.Y &&
			full_node_min.Y >= dungeon_ymin && full_node_max.Y <= dungeon_ymax) {
		u16 num_dungeons = std::fmax(std::floor(NoiseFractal3D(&np_dungeons, node_min.X,
											 node_min.Y, node_min.Z, seed)),
				0.0f);

		if (num_dungeons >= 1) {
			PseudoRandom ps(blockseed + 4713);

			DungeonParams dp;

			dp.seed = seed;
			dp.num_dungeons = num_dungeons;
			dp.only_in_ground = true;
			dp.corridor_len_min = 1;
			dp.corridor_len_max = 13;
			dp.num_rooms = ps.range(
					2, fmDungeonRoomLimit(sp->np_dungeon_room_count.far_scale, node_min));
			dp.start_room_scale = fmDungeonLayoutScale(
					sp->np_dungeon_start_room_size.far_scale, node_min);
			dp.large_room_chance = (ps.range(1, 4) == 1) ? 1 : 0;

			dp.np_alt_wall =
					NoiseParams(-0.4, 1.0, v3f(40.0, 40.0, 40.0), 32474, 6, 1.1, 2.0);

			if ((spflags & MGV6_TEMPLES) && getBiome(0, node_min) == BT_DESERT) {
				dp.c_wall = c_desert_stone;
				dp.c_alt_wall = CONTENT_IGNORE;
				dp.c_stair = c_stair_desert_stone;

				dp.diagonal_dirs = true;
				dp.holesize = decltype(dp.holesize)(2, 3, 2);
				dp.room_size_min = decltype(dp.room_size_min)(6, 9, 6);
				dp.room_size_max = decltype(dp.room_size_max)(10, 11, 10);
				dp.room_size_large_min = decltype(dp.room_size_large_min)(10, 13, 10);
				dp.room_size_large_max = decltype(dp.room_size_large_max)(18, 21, 18);
				dp.notifytype = GENNOTIFY_TEMPLE;
			} else {
				dp.c_wall = c_cobble;
				dp.c_alt_wall = c_mossycobble;
				dp.c_stair = c_stair_cobble;

				dp.diagonal_dirs = false;
				dp.holesize = decltype(dp.holesize)(1, 2, 1);
				dp.room_size_min = decltype(dp.room_size_min)(4, 4, 4);
				dp.room_size_max = decltype(dp.room_size_max)(8, 6, 8);
				dp.room_size_large_min = decltype(dp.room_size_large_min)(8, 8, 8);
				dp.room_size_large_max = decltype(dp.room_size_large_max)(16, 16, 16);
				dp.notifytype = GENNOTIFY_DUNGEON;
			}

			DungeonGen dgen(ndef, &gennotify, &dp);
			dgen.generate(vm, blockseed, full_node_min, full_node_max);
		}
	}

	// Add top and bottom side of water to transforming_liquid queue
	updateLiquid(&data->transforming_liquid, full_node_min, full_node_max);

	// Add surface nodes
	growGrass();

	// Generate some trees, and add grass, if a jungle
	if (spflags & MGV6_TREES)
		placeTreesAndJungleGrass();

	// Generate the registered decorations
	if (flags & MG_DECORATIONS)
		m_emerge->decomgr->placeAllDecos(this, blockseed, node_min, node_max);

	// Generate the registered ores
	if (flags & MG_ORES)
		m_emerge->oremgr->placeAllOres(this, blockseed, node_min, node_max);

	// Limit floatland shadows
	bool propagate_shadow =
			!((spflags & MGV6_FLOATLANDS) && node_max.Y >= floatland_ymin - csize.Y * 2 &&
					node_min.Y <= floatland_ymax);

	// Calculate lighting
	if (flags & MG_LIGHT)
		calcLighting(node_min - decltype(node_min)(1, 1, 1) * MAP_BLOCKSIZE,
				node_max + decltype(node_min)(1, 0, 1) * MAP_BLOCKSIZE, full_node_min,
				full_node_max, propagate_shadow);

	this->generating = false;
}
// ===

void MapgenIndev::calculateNoise()
{
	MapgenV6::calculateNoise();

	layers_prepare(node_min, node_max);

	int ocean_min =
			baseTerrainLevel(
					sp->np_terrain_base.offset - farscale(sp->np_terrain_base.far_scale,
														 node_min.X, node_min.Z) *
														 sp->np_terrain_base.scale,
					sp->np_terrain_higher.offset -
							farscale(sp->np_terrain_higher.far_scale, node_min.X,
									node_min.Z) *
									sp->np_terrain_higher.scale,
					sp->np_steepness.offset -
							farscale(sp->np_steepness.far_scale, node_min.X, node_min.Z) *
									sp->np_steepness.scale,
					sp->np_height_select.offset - farscale(sp->np_height_select.far_scale,
														  node_min.X, node_min.Z) *
														  sp->np_height_select.scale) -
			MAP_BLOCKSIZE;

	cave_prepare(node_min, node_max, sp->paramsj.get("cave_indev", ocean_min).asInt());
}

MapgenIndevParams::MapgenIndevParams()
{
	// fm: Indev dungeon layout profiles
	np_dungeon_room_count.far_scale = {
			.value = 1.8f, .period = 143000, .reset = 55000, .start = 0};
	np_dungeon_start_room_size.far_scale = {
			.value = 1.35f, .period = 91000, .reset = 34000, .start = 0};
	// ===
	// stagger far terrain, cave, and floatland profiles for exploration.
	np_terrain_base = NoiseParams(
			-4, 20, v3f(250, 250, 250), 82341, 5, 0.6, 2.0, NOISE_FLAG_DEFAULTS);
	np_terrain_base.far_scale = {.value = 1.6f,
			.period = 31000,
			.reset = 9000,
			.growth = 1.12,
			.maximum = 3.2,
			.start = 37500};
	np_terrain_higher = NoiseParams(
			20, 16, v3f(500, 500, 500), 85039, 5, 0.6, 2.0, NOISE_FLAG_DEFAULTS);
	np_terrain_higher.far_scale = {.value = 2.8f,
			.period = 47000,
			.reset = 12000,
			.growth = 1.22,
			.maximum = 8,
			.start = 31000};
	fmSetFarNoiseShape(np_terrain_higher, 1.07f, 1.10f, 1.02f, 31000);
	np_steepness = NoiseParams(
			0.85, 0.5, v3f(125, 125, 125), -932, 5, 0.7, 2.0, NOISE_FLAG_DEFAULTS);
	np_steepness.far_scale = {.value = 1.2f,
			.period = 37000,
			.reset = 14000,
			.growth = 1.06,
			.maximum = 1.5,
			.start = 51500};
	np_height_select = NoiseParams(
			0.5, 1, v3f(250, 250, 250), 4213, 5, 0.69, 2.0, NOISE_FLAG_DEFAULTS);
	np_height_select.far_scale = {.value = 1.45f,
			.period = 17000,
			.reset = 5500,
			.growth = 1.08,
			.maximum = 2,
			.start = 34500};
	np_mud = NoiseParams(
			4, 2, v3f(200, 200, 200), 91013, 3, 0.55, 2.0, NOISE_FLAG_DEFAULTS, 1, 1, 1);
	np_beach = NoiseParams(
			0, 1, v3f(250, 250, 250), 59420, 3, 0.50, 2.0, NOISE_FLAG_DEFAULTS, 1, 1, 1);
	np_beach.far_scale = {
			.value = 1.20f, .period = 73000, .reset = 28000, .start = 31000};
	np_biome = NoiseParams(
			0, 1, v3f(250, 250, 250), 9130, 3, 0.50, 2.0, NOISE_FLAG_DEFAULTS, 1, 1, 1);
	np_floatland = NoiseParams(
			0.0, 0.6, v3f(384, 96, 384), 1009, 4, 0.75, 1.618, NOISE_FLAG_DEFAULTS);
	np_floatland.far_scale = {.value = 1.6f,
			.period = 53000,
			.reset = 17000,
			.growth = 1.10,
			.maximum = 2.6,
			.start = 65000};
	np_layers = NoiseParams(500, 500, v3f(100, 100, 100), 3663, 5, 0.6, 2.0,
			NOISE_FLAG_DEFAULTS, 1, 1, 0.5);
	np_cave_indev = NoiseParams(
			0, 1000, v3f(500, 500, 500), 3664, 4, 0.8, 2.0, NOISE_FLAG_DEFAULTS);
	np_cave_indev.far_scale = {.value = 1.5f,
			.period = 39000,
			.reset = 12000,
			.growth = 1.14,
			.maximum = 3,
			.start = 58000};
}

void MapgenIndevParams::readParams(const Settings *settings)
{
	MapgenV6Params::readParams(settings);
	// fm: Indev dungeon layout profiles
	settings->getNoiseParams("mg_dungeon_room_count", np_dungeon_room_count);
	settings->getNoiseParams("mg_dungeon_start_room_size", np_dungeon_start_room_size);
	// ===
	// Indev has its own exposed flags; retain v6 flags as a legacy fallback.
	if (settings->exists("mgindev_spflags")) {
		settings->getFlagStrNoEx("mgindev_spflags", spflags, flagdesc_mapgen_v6);
	}

	auto mg_params = settings->getJson("mg_params", paramsj);
	if (!mg_params.isNull())
		paramsj = mg_params;

	settings->getPosNoEx("mgindev_floatland_ymin", floatland_ymin);
	settings->getPosNoEx("mgindev_floatland_ymax", floatland_ymax);
	settings->getPosNoEx("mgindev_floatland_taper", floatland_taper);
	settings->getFloatNoEx("mgindev_float_taper_exp", float_taper_exp);
	settings->getFloatNoEx("mgindev_floatland_density", floatland_density);
	settings->getPosNoEx("mgindev_floatland_ywater", floatland_ywater);

	settings->getNoiseParamsFromGroup("mgindev_np_terrain_base", np_terrain_base);
	settings->getNoiseParamsFromGroup("mgindev_np_terrain_higher", np_terrain_higher);
	settings->getNoiseParamsFromGroup("mgindev_np_steepness", np_steepness);
	settings->getNoiseParamsFromGroup("mgindev_np_height_select", np_height_select);
	settings->getNoiseParamsFromGroup("mgindev_np_mud", np_mud);
	settings->getNoiseParamsFromGroup("mgindev_np_beach", np_beach);
	settings->getNoiseParamsFromGroup("mgindev_np_biome", np_biome);
	settings->getNoiseParamsFromGroup("mgindev_np_floatland", np_floatland);
	settings->getNoiseParamsFromGroup("mg_np_layers", np_layers);
	settings->getNoiseParamsFromGroup("mgindev_np_cave_indev", np_cave_indev);
}

void MapgenIndevParams::writeParams(Settings *settings) const
{
	MapgenV6Params::writeParams(settings);
	// fm: Indev dungeon layout profiles
	settings->setNoiseParams("mg_dungeon_room_count", np_dungeon_room_count);
	settings->setNoiseParams("mg_dungeon_start_room_size", np_dungeon_start_room_size);
	// ===
	settings->setFlagStr("mgindev_spflags", spflags, flagdesc_mapgen_v6);

	settings->setJson("mg_params", paramsj);

	settings->setPos("mgindev_floatland_ymin", floatland_ymin);
	settings->setPos("mgindev_floatland_ymax", floatland_ymax);
	settings->setPos("mgindev_floatland_taper", floatland_taper);
	settings->setFloat("mgindev_float_taper_exp", float_taper_exp);
	settings->setFloat("mgindev_floatland_density", floatland_density);
	settings->setPos("mgindev_floatland_ywater", floatland_ywater);

	settings->setNoiseParams("mgindev_np_terrain_base", np_terrain_base);
	settings->setNoiseParams("mgindev_np_terrain_higher", np_terrain_higher);
	settings->setNoiseParams("mgindev_np_steepness", np_steepness);
	settings->setNoiseParams("mgindev_np_height_select", np_height_select);
	settings->setNoiseParams("mgindev_np_mud", np_mud);
	settings->setNoiseParams("mgindev_np_beach", np_beach);
	settings->setNoiseParams("mgindev_np_biome", np_biome);
	settings->setNoiseParams("mgindev_np_floatland", np_floatland);

	settings->setNoiseParams("mg_np_layers", np_layers);
	settings->setNoiseParams("mgindev_np_cave_indev", np_cave_indev);
}

void MapgenIndevParams::setDefaultSettings(Settings *settings)
{
	settings->setDefault("mgindev_spflags", flagdesc_mapgen_v6,
			MGV6_JUNGLES | MGV6_SNOWBIOMES | MGV6_TREES | MGV6_BIOMEBLEND | MGV6_MUDFLOW |
					MGV6_FLOATLANDS);

	settings->setDefault("mgv6_spflags", flagdesc_mapgen_v6,
			MGV6_JUNGLES | MGV6_SNOWBIOMES | MGV6_TREES | MGV6_BIOMEBLEND | MGV6_MUDFLOW |
					MGV6_FLOATLANDS);
	;
}

void MapgenIndev::generateCaves(int max_stone_y)
{
	MapgenV6::generateCaves(max_stone_y);
	return;

	/*
	float cave_amount = NoisePerlin2D(np_cave, node_min.X, node_min.Y, seed);
	int volume_nodes = (node_max.X - node_min.X + 1) *
					   (node_max.Y - node_min.Y + 1) * MAP_BLOCKSIZE;
	cave_amount = MYMAX(0.0, cave_amount);
	u32 caves_count = cave_amount * volume_nodes / 50000;
	u32 bruises_count = 1;
	PseudoRandom ps(blockseed + 21343);
	PseudoRandom ps2(blockseed + 1032);

	if (ps.range(1, 6) == 1)
		bruises_count = ps.range(0, ps.range(0, 2));
	
	if (getBiome(node_min) == BT_DESERT) {
		caves_count   /= 3;
		bruises_count /= 3;
	}
	
	for (u32 i = 0; i < caves_count + bruises_count; i++) {
		bool large_cave = (i >= caves_count);
		CaveIndev cave(this, &ps, &ps2, node_min, large_cave);

		cave.makeCave(node_min, node_max, max_stone_y);
	}
*/
}

//not used
#if 0
CaveIndev::CaveIndev(MapgenIndev *mg, PseudoRandom *ps, PseudoRandom *ps2,
				v3POS node_min, bool is_large_cave) {
	this->mg = mg;
	this->vm = mg->vm;
	this->ndef = mg->ndef;
	this->water_level = mg->water_level;
	this->large_cave = is_large_cave;
	this->ps  = ps;
	this->ps2 = ps2;
	this->c_water_source = mg->c_water_source;
	this->c_lava_source  = mg->c_lava_source;
	this->c_ice          = mg->c_ice;

	min_tunnel_diameter = 2;
	max_tunnel_diameter = ps->range(2,6);
	dswitchint = ps->range(1,14);
	flooded = large_cave && ps->range(0,4);
	if (large_cave) {
		part_max_length_rs = ps->range(2,4);
		float scale = farscale(0.4, node_min.X, node_min.Y, node_min.Z);
		if (node_min.Y < -100 && !ps->range(0, scale * 14)) { //huge
			flooded = !ps->range(0, 10);
			tunnel_routepoints = ps->range(10, 50);
			min_tunnel_diameter = 30;
			max_tunnel_diameter = ps->range(40, ps->range(50, 80));
		} else {
			tunnel_routepoints = ps->range(5, ps->range(15,30));
			min_tunnel_diameter = 5;
			max_tunnel_diameter = ps->range(7, ps->range(8,24));
		}
	} else {
		part_max_length_rs = ps->range(2,9);
		tunnel_routepoints = ps->range(10, ps->range(15,30));
	}
	large_cave_is_flat = (ps->range(0,1) == 0);
}
#endif

void MapgenIndev::generateExperimental()
{
}

int MapgenIndev::generateGround()
{
	//TimeTaker timer1("Generating ground level");
	MapNode n_air(CONTENT_AIR), n_water_source(c_water_source);
	MapNode n_stone(c_stone), n_desert_stone(c_desert_stone);
	MapNode n_ice(c_ice), n_dirt(c_dirt), n_sand(c_sand), n_gravel(c_gravel),
			n_lava_source(c_lava_source);

	//// Floatlands
	// 'Generate floatlands in this mapchunk' bool for
	// simplification of condition checks in y-loop.
	bool gen_floatlands = false;
	size_t cache_index = 0;
	// Y values where floatland tapering starts
	pos_t float_taper_ymax = floatland_ymax - floatland_taper;
	pos_t float_taper_ymin = floatland_ymin + floatland_taper;

	if ((spflags & MGV6_FLOATLANDS) && node_max.Y >= floatland_ymin &&
			node_min.Y <= floatland_ymax) {
		gen_floatlands = true;
		// Calculate noise for floatland generation
		noise_floatland->noiseMap3D(node_min.X, node_min.Y - y_oversize_down, node_min.Z);

		// Cache floatland noise offset values, for floatland tapering
		for (pos_t y = node_min.Y - y_oversize_down; y <= node_max.Y + y_oversize_up;
				y++, cache_index++) {
			float float_offset = 0.0f;
			if (y > float_taper_ymax) {
				float_offset = std::pow((y - float_taper_ymax) / (float)floatland_taper,
									   float_taper_exp) *
							   4.0f;
			} else if (y < float_taper_ymin) {
				float_offset = std::pow((float_taper_ymin - y) / (float)floatland_taper,
									   float_taper_exp) *
							   4.0f;
			}
			float_offset_cache[cache_index] = float_offset;
		}
	}

	int stone_surface_max_y = -MAX_MAP_GENERATION_LIMIT;
	u32 index = 0;

	for (pos_t z = node_min.Z; z <= node_max.Z; z++)
		for (pos_t x = node_min.X; x <= node_max.X; x++, index++) {
			// Surface height
			pos_t surface_y = (pos_t)baseTerrainLevelFromMap(index);

			// Log it
			if (surface_y > stone_surface_max_y)
				stone_surface_max_y = surface_y;

			auto bt = getBiome(index, v3pos_t(x, surface_y, z));

			const auto heat =
					m_emerge->env->m_use_weather
							? m_emerge->env->getServerMap().updateBlockHeat(m_emerge->env,
									  v3pos_t(x, node_max.Y, z), nullptr, &heat_cache)
							: 0;

			// Fill ground with stone
			auto em = vm->m_area.getExtent();
			u32 i = vm->m_area.index(x, node_min.Y, z);

			cache_index = 0;
			u32 index3d = (z - node_min.Z) * zstride + (x - node_min.X);

			for (pos_t y = node_min.Y - y_oversize_down; y <= node_max.Y + y_oversize_up;
					y++, index3d += ystride, cache_index++) {
				if (!vm->m_data[i]) {

					if (y <= surface_y) {
						if (cave_noise_threshold && noise_cave_indev->result[index3d] >
															cave_noise_threshold) {
							vm->m_data[i] = n_air;
						} else {
							auto n = (y > water_level - surface_y && bt == BT_DESERT)
											 ? n_desert_stone
											 : layers_get(index3d);
							bool protect = n.getContent() != CONTENT_AIR;
							if (cave_noise_threshold &&
									noise_cave_indev->result[index3d] >
											cave_noise_threshold - 50) {
								vm->m_data[i] =
										protect ? n_stone : n; //cave shell without layers
								protect = true;
							} else {
								vm->m_data[i] = n;
							}
							if (protect)
								vm->m_flags[i] |= VOXELFLAG_CHECKED2; // no cave liquid
						}

					} else if (gen_floatlands &&
							   getFloatlandTerrainFromMap(
									   index3d, float_offset_cache[cache_index])) {
						//vm->m_data[vi] = n_stone; // Floatland terrain
						vm->m_data[i] = layers_get(index3d);
						if (y > stone_surface_max_y)
							stone_surface_max_y = y;

					} else if (y <= water_level) {
						vm->m_data[i] =
								(heat < 0 && y > heat / 3) ? n_ice : n_water_source;
						if (liquid_pressure > 0 && y <= 0) {
							const int pressure =
									((ItemGroupList)m_emerge->ndef->get(vm->m_data[i])
													.groups)["pressure"];
							if (pressure > 0) {
								int add = water_level - y;
								if (add > pressure)
									add = pressure;
								vm->m_data[i].addLevel(m_emerge->ndef, add, 1);
							}
						}
					} else if (gen_floatlands && y >= float_taper_ymax &&
							   y <= floatland_ywater) {
						//vm->m_data[vi] = n_water; // Water for solid floatland layer only
						vm->m_data[i] = (heat < 0 && y - float_taper_ymax > heat / 3)
												? n_ice
												: n_water_source;
					} else {
						vm->m_data[i] = n_air;
					}
				}
				vm->m_area.add_y(em, i, 1);
			}
		}

	return stone_surface_max_y;
}

bool MapgenIndev::getFloatlandTerrainFromMap(int idx_xyz, float float_offset)
{
	return noise_floatland->result[idx_xyz] + floatland_density - float_offset >= 0.0f;
}
