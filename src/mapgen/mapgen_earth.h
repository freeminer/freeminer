/*
Copyright (C) 2024 proller <proler@gmail.com>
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

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>

#include "earth/hgt.h"
#include "earth/voxelibre_metadata.h"
#include "fm_earth_projection.h"
#include "irrlichttypes.h"
#include "mapgen/mapgen_v7.h"
#include "porting.h"
#include "filesys.h"
#include "threading/concurrent_vector.h"
#include "util/lrucache.hpp"

class PngImage;

typedef core::vector2d<double> v2d;

constexpr double EQUATOR_LEN{40075696.0};

//using ll_t = float;
using ll_t = double;
struct ll
{
	ll_t lat{};
	ll_t lon{};
};

inline std::ostream &operator<<(std::ostream &s, const ll &p)
{
	s << "(" << p.lat << "," << p.lon << ")";
	return s;
}

struct MapgenEarthParams : public MapgenV7Params
{
	MapgenEarthParams() {};
	~MapgenEarthParams() {};

	Json::Value params;
	s16 world_elevation_step = 11;

	void readParams(const Settings *settings) override;
	void writeParams(Settings *settings) const override;
	void setDefaultSettings(Settings *settings) override;
};

class MapgenEarth;

class handler_i
{
public:
	virtual void apply(MapgenEarth *) = 0;
};

struct EarthHorizontalKey
{
	pos_t min_x = 0;
	pos_t min_z = 0;
	pos_t max_x = 0;
	pos_t max_z = 0;
	bool operator==(const EarthHorizontalKey &) const = default;
};

struct EarthHorizontalKeyHash
{
	std::size_t operator()(const EarthHorizontalKey &key) const noexcept
	{
		std::size_t seed = std::hash<pos_t>{}(key.min_x);
		seed ^= std::hash<pos_t>{}(key.min_z) + 0x9e3779b9U + (seed << 6) + (seed >> 2);
		seed ^= std::hash<pos_t>{}(key.max_x) + 0x9e3779b9U + (seed << 6) + (seed >> 2);
		seed ^= std::hash<pos_t>{}(key.max_z) + 0x9e3779b9U + (seed << 6) + (seed >> 2);
		return seed;
	}
};

struct EarthVerticalBounds
{
	pos_t terrain_max_y = 0;
	bool terrain_cached = false;
	std::optional<pos_t> authored_max_y;
};

struct maps_holder_t
{
	const std::string data_root{porting::path_cache + DIR_DELIM + "earth"};
	hgts hgt_reader;
	maps_holder_t();
	using osm_ptr = std::shared_ptr<handler_i>;
	// Parsed dense-city extracts are large; keep only the active neighbourhood.
	lru_cache<std::string, osm_ptr, 4> osm_bbox;
	std::mutex download_lock;
	std::mutex osm_bbox_lock;
	std::mutex osm_http_lock;
	std::mutex osm_extract_lock;
	std::mutex vertical_bounds_lock;
	std::unordered_map<EarthHorizontalKey, EarthVerticalBounds, EarthHorizontalKeyHash>
			vertical_bounds;
	std::unique_ptr<PngImage> heat_image;
	bool tavg_legacy = true;
	bool vapr_legacy = true;
	std::unique_ptr<PngImage> global_tavg_image;
	std::array<std::unique_ptr<PngImage>, 12> global_tavg_month_images;
	std::unique_ptr<PngImage> tavg_image;
	std::array<std::unique_ptr<PngImage>, 12> tavg_month_images;
	std::unique_ptr<PngImage> vapr_image;
	std::array<std::unique_ptr<PngImage>, 12> vapr_month_images;
	std::unique_ptr<PngImage> cloud_image;
	std::array<std::unique_ptr<PngImage>, 12> cloud_month_images;
	std::unique_ptr<PngImage> wind_u_image;
	std::array<std::unique_ptr<PngImage>, 12> wind_u_month_images;
	std::unique_ptr<PngImage> wind_v_image;
	std::array<std::unique_ptr<PngImage>, 12> wind_v_month_images;
	concurrent_shared_vector<std::string> files_to_delete;
	~maps_holder_t();
};

class MapgenEarth : public MapgenV7
{
public:
	BlockMakeData *active_block_data = nullptr;
	// Positions authored by the native railway generator in this chunk.
	std::vector<v3pos_t> generated_rail_positions;
	using TileOverlayId = std::uint64_t;
	bool queueGeneratedSign(std::optional<TileOverlayId> tile_id, const v3pos_t &pos,
			const std::string &text);
	bool queueGeneratedDecal(std::optional<TileOverlayId> tile_id, const v3pos_t &pos,
			std::string texture, int map_id, s8 facing, s8 rotation, bool glow);
	bool queueGeneratedSchemEntity(std::optional<TileOverlayId> tile_id,
			const v3pos_t &pos, const std::vector<std::uint8_t> &nbt);
	bool queueVoxeLibreMetadata(
			std::optional<TileOverlayId> tile_id, VoxeLibreGeneratedMetadata metadata);
	struct TileWriteKey
	{
		pos_t x = 0, y = 0, z = 0;
		bool operator==(const TileWriteKey &) const = default;
	};
	struct TileWriteKeyHash
	{
		std::size_t operator()(const TileWriteKey &p) const noexcept
		{
			return std::hash<pos_t>{}(p.x) ^ (std::hash<pos_t>{}(p.y) << 1) ^
				   (std::hash<pos_t>{}(p.z) << 2);
		}
	};
	struct TileOverlayMergeState
	{
		std::mutex mutex;
		std::unordered_set<TileWriteKey, TileWriteKeyHash> cleared;
	};
	struct TileOverlay
	{
		struct Sign
		{
			v3pos_t pos;
			std::string text;
		};
		struct Decal
		{
			v3pos_t pos;
			std::string texture;
			int map_id = 0;
			s8 facing = 2;
			s8 rotation = 0;
			bool glow = false;
		};
		struct SchemEntity
		{
			v3pos_t pos;
			std::vector<std::uint8_t> nbt;
		};
		int min_x = 0, min_z = 0, max_x = -1, max_z = -1;
		std::mutex mutex;
		bool closed = false;
		std::unordered_map<TileWriteKey, MapNode, TileWriteKeyHash> writes;
		std::vector<TileWriteKey> clears;
		std::vector<Sign> signs;
		std::vector<Decal> decals;
		std::vector<SchemEntity> schematic_entities;
		std::vector<VoxeLibreGeneratedMetadata> voxelibre_metadata;
	};
	std::mutex tile_overlay_mutex;
	std::mutex tile_overlay_merge_mutex;
	std::unordered_map<TileOverlayId, std::shared_ptr<TileOverlay>> tile_overlays;
	std::atomic<TileOverlayId> next_tile_overlay_id{1};
	std::optional<TileOverlayId> beginTileOverlay(
			int min_x, int min_z, int max_x, int max_z);
	bool writeTileOverlay(TileOverlayId id, const v3pos_t &pos, const MapNode &node,
			bool clear = false);
	std::optional<MapNode> readTileOverlay(TileOverlayId id, const v3pos_t &pos) const;
	bool mergeTileOverlay(
			TileOverlayId id, const std::shared_ptr<TileOverlayMergeState> &state);
	void discardTileOverlay();
	MapgenEarthParams *mg_params;

	static std::unique_ptr<maps_holder_t> maps_holder;

	virtual MapgenType getType() const override { return MAPGEN_EARTH; }
	MapgenEarth(MapgenEarthParams *mg_params, EmergeParams *emerge);
	~MapgenEarth();

	void makeChunk(BlockMakeData *data) override;
	int generateTerrain() override;
	void generateBuildings() override;
	pos_t getSpawnLevelAtPoint(v2pos_t p) override;
	pos_t getGroundLevelAtPoint(v2pos_t p) override;
	pos_t getGroundLevelAtPointStep(const v2pos_t &p, block_step_t step) override;

	bool calcBlockWind(const v3pos_t &p, uint64_t seed, float timeofday, float totaltime,
			bool use_weather, weather::wind_t *wind) override;

	v3d scale{1, 1, 1};
	v3d center{0, 0, 0};
	// Public geometry API for later gravity and authored-object placement.
	fm_earth::Adapter projection;
	bool surface_2d() override { return !projection.curved; }
	bool visible_water_level(const v3pos_t &p) override;
	fm_earth::Sample sampleEarth(const v3pos_t &p) const;
	double projectedElevation(const fm_earth::Sample &sample, block_step_t step);
	v3pos_t climatePosition(const v3pos_t &p) const;
	void configureProjection(const Json::Value &params);
	template <class Projection>
	int generateProjectedTerrain();
	template <class Projection>
	void bindProjection(const fm_earth::Parameters &params);
	int (MapgenEarth::*projected_terrain)() = nullptr;
	pos_t projectedGroundLevel(const v2pos_t &p, block_step_t step);
	bool no_layers = false;
	bool earth_layers = false;

	MapNode n_air, n_water, n_stone;

	MapNode layers_get(float value, float max);
	MapNode earth_layer_get(pos_t x, pos_t y, pos_t z, pos_t surface_y, float heat);
	bool visible(
			const v3pos_t &p, std::optional<pos_t> surface_y, block_step_t step) override;
	MapNode visible_content(
			const v3pos_t &p, bool use_weather, block_step_t step) override;

	pos_t get_height(pos_t x, pos_t z, block_step_t step);
	EarthHorizontalKey horizontalKey() const;
	pos_t cachedOrComputeTerrainMaxY();
	std::optional<pos_t> cachedAuthoredMaxY() const;
	void cacheAuthoredMaxY(pos_t max_y);
	void fillChunkWithAir();
	ll pos_to_ll(pos_t x, pos_t z) const;
	ll pos_to_ll(const v3pos_t &p) const;
	v2pos_t ll_to_pos(const ll &l) const;
	v3pos_t ll_to_pos3(const ll &l, double altitude = 0.0) const;

	weather::heat_t calcBlockHeat(const v3pos_t &p, uint64_t seed, float timeofday,
			float totaltime, bool use_weather) override;
	weather::humidity_t calcBlockHumidity(const v3pos_t &p, uint64_t seed,
			float timeofday, float totaltime, bool use_weather) override;

	struct Stat
	{
		std::atomic_int set{};
		std::atomic_int miss{};
		std::atomic_int level{};
		std::atomic_int check{};
		std::atomic_int fill{};
		void clean() { set = miss = level = check = fill = 0; }
	} stat;

	static constexpr auto MAX_BUILDING_HEIGHT = 1100;
};
