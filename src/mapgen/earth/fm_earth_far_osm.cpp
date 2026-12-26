/*
Copyright (C) 2026 proler <proler@gmail.com>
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

#include "fm_earth_far_osm.h"

#include <filesystem>
#include <set>

#include "fm_earth_far_osm_build.h"
#include "fm_earth_far_osm_cache.h"
#include "emerge.h"
#include "serverenvironment.h"

#if USE_OSMIUM

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <osmium/handler.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/sparse_mem_array.hpp>
#include <osmium/io/file.hpp>
#include <osmium/io/reader.hpp>
#include <osmium/osm/node.hpp>
#include <osmium/osm/relation.hpp>
#include <osmium/osm/way.hpp>
#include <osmium/visitor.hpp>

#include "constants.h"
#include "log.h"
#include "map.h"
#include "mapblock.h"
#include "mapgen/earth/arnis-cpp/src/block_definitions.h"
#include "mapgen/earth/arnis_block.h"
#include "mapgen/earth/osmium-inl.h"
#include "profiler.h"
#include "server.h"
#include "servermap.h"
#include "settings.h"
#include "util/numeric.h"

namespace arnis
{
void init(MapgenEarth *mg);
}

namespace earth_far_osm
{
namespace
{
using Points = std::vector<Point>;
using Cells = std::array<Cell, block_volume>;

// The same projection as MapgenEarth::pos_to_ll / ll_to_pos for flat worlds, in
// double precision so that distant far blocks keep their exact coordinates.
constexpr double metres_per_degree = EQUATOR_LEN / 360.0;

double toLongitude(const MapgenEarth &mg, double x)
{
	return x * mg.scale.X / metres_per_degree + mg.center.X;
}

double toLatitude(const MapgenEarth &mg, double z)
{
	return z * mg.scale.Z / metres_per_degree + mg.center.Z;
}

// Terrain surface for a cell sample, in nodes. NaN marks a position without
// elevation data.
double groundAt(const MapgenEarth &mg, std::int64_t x, std::int64_t z, block_step_t step)
{
	auto *holder = MapgenEarth::maps_holder.get();
	if (!holder || !mg.mg_params)
		return std::numeric_limits<double>::quiet_NaN();
	const double lat = toLatitude(mg, static_cast<double>(z));
	const double lon = toLongitude(mg, static_cast<double>(x));
	if (!(lat > -90.0 && lat < 90.0 && lon > -180.0 && lon < 180.0))
		return std::numeric_limits<double>::quiet_NaN();
	const auto height = holder->hgt_reader.get(static_cast<float>(lat),
			static_cast<float>(lon), step, mg.mg_params->world_elevation_step);
	const double ground = std::ceil(height / mg.scale.Y) - mg.center.Y;
	return std::isfinite(ground) ? ground : std::numeric_limits<double>::quiet_NaN();
}

bool enabled()
{
	bool value = true;
	g_settings->getBoolNoEx("earth_far_osm", value);
	return value;
}

// The defaults follow the distance at which the far mesh uses a step: step 8 is
// used from about 130 km, step 9 from about 260 km. Large areas stay meaningful
// there, small details do not.
block_step_t buildingsStep()
{
	s16 value = 12;
	g_settings->getS16NoEx("earth_far_osm_buildings", value);
	return static_cast<block_step_t>(rangelim(value, s16(1), s16(cache_step_max)));
}

// Highest far mesh step up to which an OSM feature is still drawn into far
// blocks. Zero disables the feature. The step is capped at the highest step the
// cache distinguishes, so the cache never has to be rebuilt for a higher setting.
block_step_t featureStep(const char *name, s16 default_step)
{
	s16 value = default_step;
	g_settings->getS16NoEx(name, value);
	return static_cast<block_step_t>(rangelim(value, s16(0), s16(cache_step_max)));
}

bool roadsAtStep(block_step_t step)
{
	return featureStep("earth_far_osm_roads", 12) >= step;
}

bool lightsAtStep(block_step_t step)
{
	return featureStep("earth_far_osm_lights", 11) >= step;
}

bool airportsAtStep(block_step_t step)
{
	return featureStep("earth_far_osm_airports", 13) >= step;
}

bool waterAtStep(block_step_t step)
{
	return featureStep("earth_far_osm_water", 15) >= step;
}

bool landCoverAtStep(block_step_t step)
{
	return featureStep("earth_far_osm_landcover", 15) >= step;
}

// A block is only generated when at least one feature is still drawn at its step.
bool anyFeatureAtStep(block_step_t step)
{
	return buildingsStep() >= step || roadsAtStep(step) || lightsAtStep(step) ||
		   airportsAtStep(step) || waterAtStep(step) || landCoverAtStep(step);
}

// Nodes of the far block land cover, resolved by the names of the running game.
content_t landContent(const NodeDefManager &ndef, Cell kind)
{
	const auto usable = [&](content_t id) {
		if (id == CONTENT_IGNORE || id == CONTENT_AIR || id == CONTENT_UNKNOWN ||
				id >= ndef.size())
			return false;
		const auto &feature = ndef.get(id);
		return storableNodeName(feature.name) && !feature.isLiquid();
	};
	const auto first = [&](std::initializer_list<const char *> names) {
		for (const auto *name : names) {
			const auto id = ndef.getId(name);
			if (usable(id))
				return id;
		}
		return static_cast<content_t>(CONTENT_IGNORE);
	};
	// Every kind falls back to a plainer ground of the same colour family.
	switch (kind) {
	case Cell::Forest:
		return first({"default:leaves", "mcl_core:leaves", "default:pine_needles",
				"mcl_core:spruceleaves", "default:dirt_with_grass",
				"mcl_core:dirt_with_grass"});
	case Cell::Field:
		return first({"default:dirt_with_dry_grass", "mcl_core:dirt_with_dry_grass",
				"default:dry_dirt_with_dry_grass", "default:dirt_with_grass",
				"mcl_core:dirt_with_grass"});
	case Cell::Grass:
		return first({"default:dirt_with_grass", "mcl_core:dirt_with_grass",
				"default:dirt", "mcl_core:dirt"});
	case Cell::Sand:
		return first({"default:sand", "mcl_core:sand", "default:desert_sand",
				"mcl_core:desert_sand", "mapgen_sand"});
	case Cell::Rock:
		return first({"default:stone", "mcl_core:stone", "default:cobble",
				"mcl_core:cobble", "mapgen_stone"});
	case Cell::Ice:
		return first({"default:ice", "mcl_core:ice", "mcl_core:packed_ice",
				"mcl_core:blue_ice", "mapgen_ice"});
	case Cell::Snow:
		return first({"mcl_core:snowblock", "default:snowblock", "default:snow",
				"mcl_core:snow", "mapgen_snow", "default:ice", "mcl_core:ice",
				"mapgen_ice"});
	case Cell::Urban:
		return first({"default:stonebrick", "mcl_core:stonebrick", "default:cobble",
				"mcl_core:cobble", "default:stone", "mcl_core:stone", "mapgen_stone"});
	case Cell::Bare:
		return first({"default:dirt", "mcl_core:dirt", "default:coarse_dirt",
				"mcl_core:coarse_dirt", "mapgen_dirt", "mapgen_stone"});
	default:
		return CONTENT_IGNORE;
	}
}

// The client draws the terrain surface in the cell above the ground when its far
// mesh underground depth is not negative.
bool surfaceRoundUp()
{
	return g_settings->getS16("farmesh_surface_depth") >= 0;
}

double minCells()
{
	float value = 0.5f;
	g_settings->getFloatNoEx("earth_far_osm_min_cells", value);
	return std::max(0.0f, value);
}

// The cache rules of the running settings. Any change makes the far OSM cache
// stale, because feature buckets are capped by these limits.
CacheInfo currentCacheInfo()
{
	CacheInfo info;
	info.version = cache_version;
	info.min_cells = minCells();
	info.buildings = static_cast<std::uint8_t>(buildingsStep());
	info.roads = static_cast<std::uint8_t>(featureStep("earth_far_osm_roads", 12));
	info.lights = static_cast<std::uint8_t>(featureStep("earth_far_osm_lights", 11));
	info.airports = static_cast<std::uint8_t>(featureStep("earth_far_osm_airports", 13));
	info.water = static_cast<std::uint8_t>(featureStep("earth_far_osm_water", 15));
	info.landcover =
			static_cast<std::uint8_t>(featureStep("earth_far_osm_landcover", 15));
	info.max_step = std::max({info.buildings, info.roads, info.lights, info.airports,
			info.water, info.landcover});
	if (info.max_step == 0)
		info.max_step = 1;
	return info;
}

Projection toProjection(const MapgenEarth &mg)
{
	return Projection{mg.center.X, mg.center.Z, mg.center.Y, mg.scale.X, mg.scale.Z,
			mg.scale.Y, EQUATOR_LEN / 360.0};
}

double heightScale(const MapgenEarth &mg)
{
	return heightScale(toProjection(mg));
}

struct Key
{
	bpos_t x{}, y{}, z{};
	block_step_t step{};
	// clang-format off
	auto operator<=>(const Key &) const = default;
	// clang-format on
};

struct Job
{
	MapgenEarth *mg{};
	Server *server{};
	Key key{};
};

class Generator
{
public:
	void request(MapgenEarth *mg, Server *server, const Key &key)
	{
		bool start = false;
		{
			const std::lock_guard lock(m_mutex);
			if (!m_queued.emplace(key).second)
				return;
			// Keep the queue bounded. Old entries are from areas the client has
			// already left; dropping them lets the current requests be served.
			if (m_queue.size() >= queued_blocks_limit) {
				m_queued.erase(m_queue.front().key);
				m_queue.pop_front();
				g_profiler->add("Server: Earth far OSM dropped", 1);
			}
			m_queue.push_back(Job{mg, server, key});
			if (!m_draining) {
				m_draining = true;
				start = true;
			}
		}
		if (!start)
			return;
		try {
			server->enqueueAsyncTask([this]() { drain(); });
		} catch (const std::exception &error) {
			warningstream << "Earth far OSM: " << error.what() << "\n";
			stopDraining();
		}
	}

private:
	// Everything below only runs inside the single drain task.
	void drain()
	{
		for (;;) {
			std::optional<Job> job;
			{
				const std::lock_guard lock(m_mutex);
				if (m_queue.empty()) {
					m_draining = false;
					return;
				}
				job = m_queue.front();
				m_queue.pop_front();
				m_queued.erase(job->key);
			}
			if (job->server->asyncTasksStopping()) {
				stopDraining();
				return;
			}
			try {
				process(*job);
			} catch (const std::exception &error) {
				warningstream << "Earth far OSM: " << error.what() << "\n";
			}
		}
	}

	void stopDraining()
	{
		const std::lock_guard lock(m_mutex);
		m_queue.clear();
		m_queued.clear();
		m_draining = false;
	}

	void process(const Job &job)
	{
		if (!enabled() || job.key.step < 1 || !anyFeatureAtStep(job.key.step))
			return;
		auto *mg = job.mg;
		auto *server = job.server;
		if (!mg || !server || mg->projection.curved)
			return;
		if (m_empty_blocks.contains(job.key))
			return;

		const v3bpos_t bpos{job.key.x, job.key.y, job.key.z};
		// A block can stay queued after the client moved away or started a new
		// request generation. Building it would only delay the current area.
		if (!server->isFarBlockRequested(bpos, job.key.step)) {
			g_profiler->add("Server: Earth far OSM stale", 1);
			return;
		}
		std::vector<FarLight> lights;
		auto cells = build(*mg, bpos, job.key.step, lights);
		if (!cells)
			return;
		limitLights(lights);
		if (!hasContent(*cells) && lights.empty()) {
			rememberEmpty(job.key);
			return;
		}
		std::array<std::uint8_t, block_volume> night_light{};
		if (lightsAtStep(job.key.step)) {
			const auto cell = std::int64_t{1} << job.key.step;
			const auto origin_x = std::int64_t(bpos.X) * MAP_BLOCKSIZE;
			const auto origin_y = std::int64_t(bpos.Y) * MAP_BLOCKSIZE;
			const auto origin_z = std::int64_t(bpos.Z) * MAP_BLOCKSIZE;
			const auto scale = std::abs(mg->scale.X);
			const auto horizontal_metre = scale > 0.0 ? 1.0 / scale : 1.0;
			collectLightPools(
					lights, origin_x, origin_y, origin_z, cell, horizontal_metre,
					1.0 / heightScale(*mg), surfaceRoundUp(),
					[&](std::int64_t x, std::int64_t z) {
						return groundAt(*mg, x, z, job.key.step);
					},
					night_light);
		}
		if (save(*server, *mg, bpos, job.key.step, *cells, lights, night_light))
			g_profiler->add("Server: Earth far OSM blocks", 1);
	}

	static bool hasContent(const Cells &cells)
	{
		return std::find_if(cells.begin(), cells.end(), [](const Cell cell) {
			return cell == Cell::Building || cell == Cell::Road || cell == Cell::Water ||
				   isLandCell(cell);
		}) != cells.end();
	}

	void rememberEmpty(const Key &key)
	{
		// Blocks without buildings are not stored. Remember them for this server
		// session so that the periodic requests of the client do not parse the
		// same OSM tile again and again.
		if (m_empty_blocks.size() >= empty_blocks_limit)
			m_empty_blocks.erase(m_empty_blocks.begin());
		m_empty_blocks.emplace(key);
	}

	// Voxelizes one far block. Returns nothing while the OSM data is unavailable,
	// so that a later request can retry it.
	std::optional<Cells> build(const MapgenEarth &mg, const v3bpos_t &bpos,
			block_step_t step, std::vector<FarLight> &lights)
	{
		const std::int64_t cell = std::int64_t{1} << step;
		const std::int64_t origin_x = std::int64_t(bpos.X) * MAP_BLOCKSIZE;
		const std::int64_t origin_y = std::int64_t(bpos.Y) * MAP_BLOCKSIZE;
		const std::int64_t origin_z = std::int64_t(bpos.Z) * MAP_BLOCKSIZE;
		const std::int64_t side = MAP_BLOCKSIZE * cell;
		const auto ground = [&](std::int64_t x, std::int64_t z) {
			return groundAt(mg, x, z, step);
		};

		// Blocks that can not reach the terrain surface or any building skip the
		// OSM data completely.
		double lowest = std::numeric_limits<double>::infinity();
		double highest = -lowest;
		for (const std::int64_t dz : {std::int64_t{0}, side / 2, side - 1}) {
			for (const std::int64_t dx : {std::int64_t{0}, side / 2, side - 1}) {
				const double surface = ground(origin_x + dx, origin_z + dz);
				if (!std::isfinite(surface))
					continue;
				lowest = std::min(lowest, surface);
				highest = std::max(highest, surface);
			}
		}
		Cells cells;
		cells.fill(Cell::Air);
		if (lowest > highest)
			return cells;
		const auto tallest =
				static_cast<double>(MapgenEarth::MAX_BUILDING_HEIGHT) / heightScale(mg);
		if (origin_y - cell >= highest + tallest || origin_y + side <= lowest - cell)
			return cells;

		auto tiles = loadTiles(mg, origin_x, origin_z, side, step);
		if (!tiles)
			return std::nullopt;

		fillTerrain(origin_x, origin_y, origin_z, cell, ground, cells);
		const auto horizontal_scale = std::abs(mg.scale.X);
		const auto horizontal_metre =
				horizontal_scale > 0.0 ? 1.0 / horizontal_scale : 1.0;
		const auto min_rank = minRoadRank(step);
		const auto round_up = surfaceRoundUp();
		const bool buildings = buildingsStep() >= step;
		const bool roads = roadsAtStep(step);
		const bool airports = airportsAtStep(step);
		const bool water = waterAtStep(step);
		const bool land_cover = landCoverAtStep(step);
		const bool lights_on = lightsAtStep(step);
		for (const auto &tile : *tiles) {
			if (tile->max_x < tile->min_x || tile->max_x < origin_x ||
					tile->min_x >= origin_x + side || tile->max_z < origin_z ||
					tile->min_z >= origin_z + side)
				continue;
			if (buildings)
				voxelizeFootprints(tile->footprints, tile->points, origin_x, origin_y,
						origin_z, cell, minCells(), ground, cells);
			if (roads)
				voxelizeRoads(tile->roads, tile->points, origin_x, origin_y, origin_z,
						cell, min_rank, round_up, ground, cells, Line::Road);
			if (airports) {
				voxelizeRoads(tile->roads, tile->points, origin_x, origin_y, origin_z,
						cell, min_rank, round_up, ground, cells, Line::Strip);
				voxelizeAreas(tile->paved_areas, tile->points, origin_x, origin_y,
						origin_z, cell, minCells(), round_up, ground, cells, Cell::Road);
			}
			if (water) {
				voxelizeRoads(tile->roads, tile->points, origin_x, origin_y, origin_z,
						cell, min_rank, round_up, ground, cells, Line::Water);
				voxelizeAreas(tile->water_areas, tile->points, origin_x, origin_y,
						origin_z, cell, minCells(), round_up, ground, cells, Cell::Water);
			}
			if (land_cover)
				voxelizeLand(tile->land_areas, tile->points, origin_x, origin_y, origin_z,
						cell, minCells(), round_up, ground, cells);
			if (lights_on)
				collectLights(tile->footprints, tile->roads, tile->lamps, tile->points,
						origin_x, origin_z, cell, minCells(), min_rank, step,
						horizontal_metre, 1.0 / heightScale(mg), ground, lights);
		}
		// A light belongs to the block that contains its height. Without this,
		// a block above or below the terrain could be saved as air plus lights,
		// hide the client mapgen fallback, and leave a hole in the far surface.
		std::erase_if(lights, [&](const FarLight &light) {
			return light.y < origin_y || light.y >= origin_y + side;
		});
		return cells;
	}

	// Cache directory name of a 1 degree tile, independent of the source file
	// name. The source may be a 1 degree grid file or a 10 degree fallback extract.
	static std::string cacheDirName(double lat0, double lon0)
	{
		const int lat = static_cast<int>(std::floor(lat0));
		const int lon = static_cast<int>(std::floor(lon0));
		char buff[64];
		std::snprintf(buff, sizeof(buff), "%c%02d%c%03d-far", lat >= 0 ? 'N' : 'S',
				std::abs(lat), lon > 0 ? 'W' : 'E', std::abs(lon));
		return buff;
	}

	// Derives every missing level from `from` up to `to`. A level is a cumulative
	// filter of the previous one, so the levels have to be created in order.
	bool deriveLevels(const std::filesystem::path &dir, std::uint8_t from,
			std::uint8_t to, const std::string &name, const Projection &projection)
	{
		const auto key = dir.string();
		for (std::uint8_t level = from; level <= to; ++level) {
			if (std::filesystem::exists(dir / cacheStepFileName(level))) {
				m_levels[key] = level;
				continue;
			}
			CacheStats stats;
			std::string error;
			if (!deriveFarOsmCacheLevel(key, level, projection, &stats, &error)) {
				actionstream << "Earth far OSM: cache level " << static_cast<int>(level)
							 << " failed for " << name << ": " << error << "\n";
				return false;
			}
			m_tiles.erase((dir / cacheStepFileName(level)).string());
			m_levels[key] = level;
		}
		return true;
	}

	// Makes sure that the far OSM cache of the 1 degree grid tile around (lat0,
	// lon0) exists up to `step`, and returns its directory. Level 1 is built from
	// the tile's OSM data, every coarser level is derived from the previous one on
	// demand. An empty path means that it can not be built yet.
	std::filesystem::path ensureTileCache(
			const MapgenEarth &mg, double lat0, double lon0, block_step_t step)
	{
		const auto required = static_cast<std::uint8_t>(std::clamp<block_step_t>(
				step, block_step_t{1}, block_step_t{cache_step_max}));
		const ll inside{lat0 + 0.5, lon0 + 0.5};
		const auto grid = earth_osmium_detail::gridFile(inside.lat, inside.lon);
		if (grid.empty() || !std::filesystem::exists(grid)) {
			// The grid file could not be downloaded, retry later. Report it once so
			// a permanently unavailable tile is visible in the log.
			const auto key = grid.empty()
									 ? std::to_string(lat0) + "/" + std::to_string(lon0)
									 : grid;
			if (m_reported_grids.insert(key).second)
				warningstream << "Earth far OSM: OSM grid file not available: "
							  << (grid.empty() ? "(download failed)" : grid) << "\n";
			return {};
		}
		const auto root =
				std::filesystem::path(MapgenEarth::maps_holder->data_root) / "far_osm";
		const auto name = cacheDirName(lat0, lon0);
		const auto dir = root / name;
		const auto base = dir / cacheStepFileName(1);
		const auto wanted = currentCacheInfo();
		const auto projection = toProjection(mg);
		const auto key = dir.string();

		// A cache is only reused when it was built by the current rules. An older
		// cache, for example with other light rules or a different size limit, is
		// built again.
		const auto info = std::filesystem::exists(base) ? readCacheInfo(base.string())
														: std::nullopt;
		if (info && sameCacheInfo(*info, wanted)) {
			std::uint8_t available = 0;
			const auto known = m_levels.find(key);
			if (known != m_levels.end() &&
					std::filesystem::exists(dir / cacheStepFileName(known->second)))
				available = known->second;
			if (available == 0) {
				for (std::uint8_t level = 1; level <= required; ++level) {
					if (!std::filesystem::exists(dir / cacheStepFileName(level)))
						break;
					available = level;
				}
				m_levels[key] = available;
			}
			if (available < required) {
				// Levels after a gap can not be trusted, so they are derived again.
				const auto derive_from = std::max<std::uint8_t>(
						static_cast<std::uint8_t>(available + 1), 2);
				for (std::uint8_t level = derive_from; level <= required; ++level)
					std::filesystem::remove(dir / cacheStepFileName(level));
				if (!deriveLevels(dir, derive_from, required, name, projection)) {
					m_failed_tiles.emplace(name);
					return {};
				}
			}
			return dir;
		}
		if (m_failed_tiles.contains(name))
			return {};

		// Built beside the cache and moved into place, so an interrupted build never
		// looks complete.
		const auto temporary = root / (name + ".tmp");
		std::error_code error_code;
		std::filesystem::create_directories(root, error_code);
		std::filesystem::remove_all(temporary, error_code);
		CacheStats stats;
		std::string error;
		if (!buildFarOsmCache(grid, projection, lat0, lon0, wanted, temporary.string(),
					&stats, &error)) {
			std::filesystem::remove_all(temporary, error_code);
			m_failed_tiles.emplace(name);
			actionstream << "Earth far OSM: cache build failed for " << name << ": "
						 << error << "\n";
			return {};
		}
		if (required > 1 && !deriveLevels(temporary, 2, required, name, projection)) {
			std::filesystem::remove_all(temporary, error_code);
			m_levels.erase(temporary.string());
			m_failed_tiles.emplace(name);
			return {};
		}
		std::filesystem::remove_all(dir, error_code);
		std::filesystem::rename(temporary, dir, error_code);
		if (error_code) {
			m_levels.erase(temporary.string());
			std::filesystem::remove_all(temporary, error_code);
			m_failed_tiles.emplace(name);
			return {};
		}
		m_levels.erase(temporary.string());
		m_levels[key] = required;
		// A cache that was just rebuilt must not keep parsed files of the old cache
		// in memory.
		for (auto it = m_tiles.begin(); it != m_tiles.end();) {
			if (std::filesystem::path(it->first).parent_path() == dir)
				it = m_tiles.erase(it);
			else
				++it;
		}
		// Remove the old custom format directory that shared the source file name,
		// and earlier cache layouts.
		const auto base_name = std::filesystem::path(grid).stem().stem().string();
		std::filesystem::remove_all(
				root / std::filesystem::path(grid).filename(), error_code);
		std::filesystem::remove_all(root / (base_name + "-far.osm.pbf"), error_code);
		std::filesystem::remove_all(root / (base_name + "-far"), error_code);
		actionstream << "Earth far OSM: cache " << name << " built in " << stats.seconds
					 << " s: " << stats.features << " features, " << stats.bytes
					 << " bytes, level " << static_cast<int>(required) << "\n";
		return dir;
	}

	// Reads one cache PBF file into a tile. Missing and damaged files are empty.
	std::shared_ptr<const Tile> loadTileFile(
			const std::filesystem::path &path, const Projection &projection)
	{
		const auto name = path.string();
		const auto found = m_tiles.find(name);
		if (found != m_tiles.end()) {
			found->second.used = ++m_clock;
			return found->second.tile;
		}
		auto tile = std::make_shared<Tile>();
		if (!readFarOsmCache(name, projection, *tile))
			actionstream << "Earth far OSM: damaged cache file " << name << "\n";
		auto shared = std::make_shared<const Tile>(std::move(*tile));
		if (m_tiles.size() >= tile_cache_limit) {
			auto oldest = m_tiles.begin();
			for (auto it = m_tiles.begin(); it != m_tiles.end(); ++it)
				if (it->second.used < oldest->second.used)
					oldest = it;
			m_tiles.erase(oldest);
		}
		m_tiles.emplace(name, CachedTile{shared, ++m_clock});
		return shared;
	}

	// Loads the cached features of every 1 degree tile that the block touches. The
	// required level is cumulative, so its file already holds every feature that
	// is still drawn at that step.
	std::optional<std::vector<std::shared_ptr<const Tile>>> loadTiles(
			const MapgenEarth &mg, std::int64_t origin_x, std::int64_t origin_z,
			std::int64_t side, block_step_t step)
	{
		std::vector<std::shared_ptr<const Tile>> result;
		const auto lat_a = toLatitude(mg, static_cast<double>(origin_z));
		const auto lat_b = toLatitude(mg, static_cast<double>(origin_z + side));
		const auto lon_a = toLongitude(mg, static_cast<double>(origin_x));
		const auto lon_b = toLongitude(mg, static_cast<double>(origin_x + side));
		const auto lat_min = std::min(lat_a, lat_b), lat_max = std::max(lat_a, lat_b);
		const auto lon_min = std::min(lon_a, lon_b), lon_max = std::max(lon_a, lon_b);
		if (lat_max <= -90.0 || lat_min >= 90.0)
			return result;

		const auto required = static_cast<std::uint8_t>(std::clamp<block_step_t>(
				step, block_step_t{1}, block_step_t{cache_step_max}));
		const auto projection = toProjection(mg);
		// Every 1 degree tile that the block touches, at most four.
		for (auto lat0 = std::floor(lat_min); lat0 <= lat_max; lat0 += 1.0) {
			for (auto lon0 = std::floor(lon_min); lon0 <= lon_max; lon0 += 1.0) {
				// Longitude is wrapped into the usual range for the grid file name.
				const auto wrapped = lon0 - 360.0 * std::floor((lon0 + 180.0) / 360.0);
				const auto dir = ensureTileCache(mg, lat0, wrapped, required);
				if (dir.empty())
					return std::nullopt;
				const auto path = dir / cacheStepFileName(required);
				if (!std::filesystem::exists(path)) {
					// Forget the in-memory level map so a missing file is detected
					// and the chain is built again on the next request.
					m_levels.erase(dir.string());
					return std::nullopt;
				}
				result.push_back(loadTileFile(path, projection));
			}
		}
		return result;
	}

	// Returns the first candidate that is a registered solid node, so a missing
	// mapping can never put an unregistered node id into a far block.
	static content_t firstUsable(
			const NodeDefManager *ndef, std::initializer_list<content_t> candidates)
	{
		for (const content_t candidate : candidates) {
			if (candidate == CONTENT_IGNORE || candidate == CONTENT_AIR ||
					candidate == CONTENT_UNKNOWN || candidate >= ndef->size())
				continue;
			const auto &feature = ndef->get(candidate);
			if (!storableNodeName(feature.name) || feature.isLiquid())
				continue;
			return candidate;
		}
		return CONTENT_IGNORE;
	}

	content_t roadContent(MapgenEarth &mg)
	{
		const auto *ndef = mg.m_emerge ? mg.m_emerge->ndef : nullptr;
		if (!ndef)
			return CONTENT_IGNORE;
		if (!m_arnis_initialized) {
			arnis::init(&mg);
			m_arnis_initialized = true;
		}
		// Arnis blocks are MapNodes: read their content, never cast the object.
		return firstUsable(
				ndef, {arnis::block_definitions::ROAD_ASPHALT.getContent(),
							  arnis::block_definitions::GRAY_CONCRETE.getContent(),
							  mg.n_stone.getContent()});
	}

	content_t buildingContent(MapgenEarth &mg)
	{
		const auto *ndef = mg.m_emerge ? mg.m_emerge->ndef : nullptr;
		if (!ndef)
			return CONTENT_IGNORE;
		if (!m_arnis_initialized) {
			arnis::init(&mg);
			m_arnis_initialized = true;
		}
		return firstUsable(
				ndef, {arnis::block_definitions::STONE_BRICKS.getContent(),
							  arnis::block_definitions::WHITE_CONCRETE.getContent(),
							  mg.n_stone.getContent()});
	}

	bool save(Server &server, MapgenEarth &mg, const v3bpos_t &bpos, block_step_t step,
			const Cells &cells, const std::vector<FarLight> &lights,
			const std::array<std::uint8_t, block_volume> &night_light)
	{
		const auto building = buildingContent(mg);
		if (building == CONTENT_IGNORE)
			return false;
		const auto road = roadContent(mg);
		auto &map = server.getEnv().getServerMap();
		auto *dbase = GetFarDatabase({}, server.far_dbases, map.m_savedir, step);
		if (!dbase)
			return false;
		// Real merged data that arrived in the meantime stays authoritative.
		if (loadBlockNoStore(&map, dbase, bpos))
			return true;

		const MapNode unknown(CONTENT_IGNORE);
		constexpr std::size_t land_kind_count = static_cast<std::size_t>(Cell::Snow) -
												static_cast<std::size_t>(Cell::Urban) + 1;
		std::array<content_t, land_kind_count> land{};
		for (int kind = static_cast<int>(Cell::Urban);
				kind <= static_cast<int>(Cell::Snow); ++kind) {
			const auto content = landContent(*mg.m_emerge->ndef, static_cast<Cell>(kind));
			// A kind without a registered node stays with the climate terrain.
			land[kind - static_cast<int>(Cell::Urban)] =
					content == CONTENT_IGNORE ? CONTENT_IGNORE : content;
		}
		const auto land_node = [&](Cell kind, u8 light) {
			const auto content =
					land[static_cast<int>(kind) - static_cast<int>(Cell::Urban)];
			return content == CONTENT_IGNORE ? unknown : MapNode(content, light);
		};
		auto block = map.createBlankBlockNoInsert(bpos);
		for (int z = 0; z < block_cells; ++z) {
			for (int y = 0; y < block_cells; ++y) {
				for (int x = 0; x < block_cells; ++x) {
					const auto cell = cells[cellIndex(x, y, z)];
					const auto index = cellIndex(x, y, z);
					const auto lit = night_light[index];
					// A solid surface next to a lit air cell borrows its light, so
					// roads, terrain and walls near a lamp render bright themselves.
					const std::uint8_t near = nearbyNightLight(night_light, x, y, z);
					// A surface cell of a pool is drawn as air; every other cell keeps
					// its material but carries the lamp light on its own faces.
					const auto light = static_cast<u8>(LIGHT_SUN | (lit << 4));
					const auto solid_light = static_cast<u8>(LIGHT_SUN | (near << 4));
					const bool pool_air =
							lit > 0 && (cell == Cell::Air || cell == Cell::Surface);
					block->getNodeNoLock(v3pos_t(x, y, z)) =
							pool_air				 ? MapNode(CONTENT_AIR, light)
							: cell == Cell::Building ? MapNode(building, solid_light)
							: cell == Cell::Surface	 ? unknown
							: cell == Cell::Stone
									? MapNode(mg.n_stone.getContent(), solid_light)
							: cell == Cell::Road ? MapNode(road, solid_light)
							: cell == Cell::Water
									? MapNode(mg.n_water.getContent(), solid_light)
							: isLandCell(cell) ? land_node(cell, solid_light)
											   : MapNode(CONTENT_AIR, light);
				}
			}
		}
		// An old timestamp keeps later merges of real blocks authoritative.
		block->setTimestampNoChangedFlag(0);
		block->far_step = step;
		block->setGenerated(true);
		block->m_light_points = std::make_shared<MapBlock::light_points_t>();
		for (const auto &light : lights) {
			block->m_light_points->try_emplace(
					v3pos_t(static_cast<pos_t>(light.x), static_cast<pos_t>(light.y),
							static_cast<pos_t>(light.z)),
					MapBlock::makeLightPoint(
							light.level, video::SColor(255, 255, 225, 170)));
		}

		const auto compression =
				rangelim(g_settings->getS16("map_compression_level_disk"), -1, 9);
		if (!ServerMap::saveBlock(block.get(), dbase, compression))
			return false;
		server.QueueFarBlockReady(block, step);
		return true;
	}

	struct CachedTile
	{
		std::shared_ptr<const Tile> tile;
		std::uint64_t used{};
	};

	static constexpr std::size_t tile_cache_limit = 128;
	static constexpr std::size_t empty_blocks_limit = 1 << 16;

	std::mutex m_mutex;
	static constexpr std::size_t queued_blocks_limit = 8192;
	std::deque<Job> m_queue;
	std::set<Key> m_queued;
	bool m_draining{false};

	std::unordered_map<std::string, CachedTile> m_tiles;
	std::set<std::string> m_reported_grids;
	// Highest contiguous cache level available per cache directory.
	std::unordered_map<std::string, std::uint8_t> m_levels;
	// Grid tiles whose cache could not be built in this server session.
	std::unordered_set<std::string> m_failed_tiles;
	std::uint64_t m_clock{};
	std::set<Key> m_empty_blocks;
	bool m_arnis_initialized{false};
};
} // namespace

void requestBlock(
		MapgenEarth *mg, Server *server, const v3bpos_t &bpos, block_step_t step)
{
	if (!enabled() || !mg || !server || step < 1)
		return;
	static Generator generator;
	generator.request(mg, server, Key{bpos.X, bpos.Y, bpos.Z, step});
}
} // namespace earth_far_osm

#else

namespace earth_far_osm
{
void requestBlock(MapgenEarth *, Server *, const v3bpos_t &, block_step_t)
{
}
} // namespace earth_far_osm

#endif