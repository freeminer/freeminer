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

#pragma once

// Cache description of the far OSM features of one 1 degree grid tile.
//
// The cache is a directory of standard OSM PBF files, one per far mesh step.
// Every area and line is written as an OSM way that carries its node locations
// (the PBF LocationsOnWays feature), so ordinary OSM tools can inspect it. The
// tags below describe the far mesh meaning of the way. The cache version and the
// rules it was built with are stored in the standard PBF header generator
// string, which can be read without parsing the features.
//
// This only depends on the standard library, so the tag rules can be tested
// without an OSM parser.

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

#include "fm_earth_far_osm_shape.h"

namespace earth_far_osm
{
inline constexpr std::uint16_t cache_version = 1;

// Highest far mesh step the cache distinguishes. Features that are never drawn
// up to this step are left out of the cache.
inline constexpr std::uint8_t cache_step_max = 15;

// Tags of a cached feature. A way carries at least fm:kind; the other tags are
// present when they matter for the kind.
//
//   fm:kind              building, water_area, paved_area, land_*, road, strip,
//                        water_line or lamp
//   fm:bucket            highest far mesh step at which the feature is drawn
//   fm:area_milli        outline area in square nodes, in thousandths
//   fm:height_milli      height above the terrain in nodes, in thousandths
//   fm:half_width_milli  half of the drawn width in nodes, in thousandths
//   fm:rank              highway rank of a line
//   fm:lit               1 when the road carries street lights
//   fm:visible           1 when a tower is visible at every step
inline constexpr const char *cache_tag_kind = "fm:kind";
inline constexpr const char *cache_tag_bucket = "fm:bucket";
inline constexpr const char *cache_tag_area = "fm:area_milli";
inline constexpr const char *cache_tag_height = "fm:height_milli";
inline constexpr const char *cache_tag_half_width = "fm:half_width_milli";
inline constexpr const char *cache_tag_rank = "fm:rank";
inline constexpr const char *cache_tag_lit = "fm:lit";
inline constexpr const char *cache_tag_visible = "fm:visible";

inline constexpr char cache_generator_prefix[] = "freeminer-far-osm-cache-v";

// Each far mesh step has its own PBF file in the tile cache directory. A block
// at step s reads s and all coarser steps, so coarse blocks load less data.
inline std::string cacheStepFileName(std::uint8_t step)
{
	return "s" + std::to_string(step) + ".osm.pbf";
}

// What a cached feature draws.
enum class Feature : std::uint8_t
{
	Building,
	WaterArea,
	PavedArea,
	LandUrban,
	LandBare,
	LandGrass,
	LandField,
	LandForest,
	LandSand,
	LandRock,
	LandIce,
	LandSnow,
	Road,	   // a highway line
	Strip,	   // a wide paved airport line
	WaterLine, // a river, canal or stream line
	Lamp
};

inline constexpr std::uint8_t cache_flag_lit = 1;
inline constexpr std::uint8_t cache_flag_always_visible = 2;

// Description of one feature while it is built. Its points are written as OSM
// nodes in the cache file.
struct CacheRecord
{
	std::int32_t min_x{}, min_z{}, max_x{}, max_z{};
	double area{};	// outline area in square nodes
	float height{}; // above the terrain, in nodes
	float half_width{};

	// Half of the drawn width in nodes. Zero draws the line one cell wide.
	std::uint32_t count{}; // number of points
	std::uint8_t kind{};   // Feature
	std::uint8_t flags{};
	std::uint8_t rank{}; // highway rank of a line
};

// Metadata of a cache file, read from the PBF header. The feature limits are the
// highest far mesh steps at which a feature kind is still needed. Buildings and
// roads also have to be kept while their lights are used, so those limits are
// applied together with the lights limit.
struct CacheInfo
{
	std::uint16_t version{};
	std::uint8_t max_step{};
	double min_cells{};
	std::uint8_t buildings{};
	std::uint8_t roads{};
	std::uint8_t lights{};
	std::uint8_t airports{};
	std::uint8_t water{};
	std::uint8_t landcover{};
};

inline bool sameCacheInfo(const CacheInfo &a, const CacheInfo &b)
{
	return a.version == b.version && a.max_step == b.max_step &&
		   std::abs(a.min_cells - b.min_cells) < 0.0005 && a.buildings == b.buildings &&
		   a.roads == b.roads && a.lights == b.lights && a.airports == b.airports &&
		   a.water == b.water && a.landcover == b.landcover;
}

// Highest level at which a feature kind is still needed. Buildings and roads also
// feed the lights of a block, so their limits are combined with the lights limit.
inline std::uint8_t cacheLimitFor(const CacheInfo &info, Feature kind)
{
	switch (kind) {
	case Feature::Building:
		return std::max(info.buildings, info.lights);
	case Feature::Road:
		return std::max(info.roads, info.lights);
	case Feature::WaterArea:
	case Feature::WaterLine:
		return info.water;
	case Feature::PavedArea:
	case Feature::Strip:
		return info.airports;
	case Feature::LandUrban:
	case Feature::LandBare:
	case Feature::LandGrass:
	case Feature::LandField:
	case Feature::LandForest:
	case Feature::LandSand:
	case Feature::LandRock:
	case Feature::LandIce:
	case Feature::LandSnow:
		return info.landcover;
	case Feature::Lamp:
		return info.lights;
	}
	return 0;
}

inline std::string_view featureName(Feature feature)
{
	switch (feature) {
	case Feature::Building:
		return "building";
	case Feature::WaterArea:
		return "water_area";
	case Feature::PavedArea:
		return "paved_area";
	case Feature::LandUrban:
		return "land_urban";
	case Feature::LandBare:
		return "land_bare";
	case Feature::LandGrass:
		return "land_grass";
	case Feature::LandField:
		return "land_field";
	case Feature::LandForest:
		return "land_forest";
	case Feature::LandSand:
		return "land_sand";
	case Feature::LandRock:
		return "land_rock";
	case Feature::LandIce:
		return "land_ice";
	case Feature::LandSnow:
		return "land_snow";
	case Feature::Road:
		return "road";
	case Feature::Strip:
		return "strip";
	case Feature::WaterLine:
		return "water_line";
	case Feature::Lamp:
		return "lamp";
	}
	return {};
}

inline std::optional<Feature> featureFromName(std::string_view name)
{
	for (int value = static_cast<int>(Feature::Building);
			value <= static_cast<int>(Feature::Lamp); ++value) {
		const auto feature = static_cast<Feature>(value);
		if (featureName(feature) == name)
			return feature;
	}
	return std::nullopt;
}

inline Cell landCell(Feature feature)
{
	return static_cast<Cell>(
			static_cast<int>(Cell::Urban) +
			(static_cast<int>(feature) - static_cast<int>(Feature::LandUrban)));
}

inline Feature landFeature(Cell kind)
{
	return static_cast<Feature>(static_cast<int>(Feature::LandUrban) +
								(static_cast<int>(kind) - static_cast<int>(Cell::Urban)));
}

// Areas are stored as rings, lines as open polylines.
inline bool isAreaFeature(Feature feature)
{
	return feature == Feature::Building || feature == Feature::WaterArea ||
		   feature == Feature::PavedArea ||
		   (feature >= Feature::LandUrban && feature <= Feature::LandSnow);
}

// The header generator string records the cache version and the rules that the
// features were filtered with. Doubles are written as thousandths so that no
// locale dependent formatting is needed.
inline std::string cacheGenerator(const CacheInfo &info)
{
	const auto milli = static_cast<std::int64_t>(std::llround(info.min_cells * 1000.0));
	return std::string(cache_generator_prefix) + std::to_string(info.version) +
		   " max_step=" + std::to_string(info.max_step) +
		   " min_cells_milli=" + std::to_string(milli) +
		   " buildings=" + std::to_string(info.buildings) +
		   " roads=" + std::to_string(info.roads) +
		   " lights=" + std::to_string(info.lights) +
		   " airports=" + std::to_string(info.airports) +
		   " water=" + std::to_string(info.water) +
		   " landcover=" + std::to_string(info.landcover);
}

inline std::optional<CacheInfo> cacheParseGenerator(std::string_view text)
{
	if (!text.starts_with(cache_generator_prefix))
		return std::nullopt;
	const std::string_view prefix{cache_generator_prefix};
	const auto version_text = text.substr(prefix.size());
	const auto space = version_text.find(' ');
	if (space == std::string_view::npos)
		return std::nullopt;

	const auto read_number = [](std::string_view values, std::string_view key,
									 std::int64_t &result) {
		const auto at = values.find(key);
		if (at == std::string_view::npos)
			return false;
		auto begin = at + key.size();
		if (begin >= values.size() || values[begin] != '=')
			return false;
		++begin;
		auto end = values.find(' ', begin);
		if (end == std::string_view::npos)
			end = values.size();
		std::int64_t value = 0;
		const auto number = values.substr(begin, end - begin);
		if (number.empty())
			return false;
		for (const char digit : number) {
			if (digit < '0' || digit > '9')
				return false;
			value = value * 10 + (digit - '0');
			if (value > 1000000000)
				return false;
		}
		result = value;
		return true;
	};

	std::int64_t version = 0;
	for (const char digit : version_text.substr(0, space)) {
		if (digit < '0' || digit > '9')
			return std::nullopt;
		version = version * 10 + (digit - '0');
		if (version > 1000000)
			return std::nullopt;
	}
	const auto values = version_text.substr(space + 1);
	std::int64_t max_step = 0;
	std::int64_t min_cells_milli = 0;
	std::int64_t buildings = 0;
	std::int64_t roads = 0;
	std::int64_t lights = 0;
	std::int64_t airports = 0;
	std::int64_t water = 0;
	std::int64_t landcover = 0;
	if (!read_number(values, "max_step", max_step) ||
			!read_number(values, "min_cells_milli", min_cells_milli) ||
			!read_number(values, "buildings", buildings) ||
			!read_number(values, "roads", roads) ||
			!read_number(values, "lights", lights) ||
			!read_number(values, "airports", airports) ||
			!read_number(values, "water", water) ||
			!read_number(values, "landcover", landcover))
		return std::nullopt;
	if (version != cache_version || max_step < 1 || max_step > cache_step_max ||
			min_cells_milli < 0)
		return std::nullopt;
	const auto in_range = [](std::int64_t value) {
		return value >= 0 && value <= cache_step_max;
	};
	if (!in_range(buildings) || !in_range(roads) || !in_range(lights) ||
			!in_range(airports) || !in_range(water) || !in_range(landcover))
		return std::nullopt;

	CacheInfo info;
	info.version = static_cast<std::uint16_t>(version);
	info.max_step = static_cast<std::uint8_t>(max_step);
	info.min_cells = static_cast<double>(min_cells_milli) / 1000.0;
	info.buildings = static_cast<std::uint8_t>(buildings);
	info.roads = static_cast<std::uint8_t>(roads);
	info.lights = static_cast<std::uint8_t>(lights);
	info.airports = static_cast<std::uint8_t>(airports);
	info.water = static_cast<std::uint8_t>(water);
	info.landcover = static_cast<std::uint8_t>(landcover);
	return info;
}

// Bucket of an outline: the highest step up to which it passes the size rule.
// Zero means that it is never drawn.
inline std::uint8_t cacheBucketForArea(
		double area, double min_cells, std::uint8_t max_step)
{
	std::uint8_t bucket = 0;
	double threshold = min_cells * 4.0; // a cell of step 1 has 2 * 2 nodes
	for (int step = 1; step <= max_step; ++step) {
		if (area < threshold)
			break;
		bucket = static_cast<std::uint8_t>(step);
		threshold *= 4.0;
	}
	return bucket;
}

// Bucket of a line: the highest step up to which its highway rank is still drawn.
inline std::uint8_t cacheBucketForRank(std::uint8_t rank, std::uint8_t max_step)
{
	std::uint8_t bucket = 0;
	for (int step = 1; step <= max_step; ++step) {
		if (rank < minRoadRank(step))
			break;
		bucket = static_cast<std::uint8_t>(step);
	}
	return bucket;
}

// Bucket of a street lamp: the highest step up to which the light thinning keeps it.
inline std::uint8_t cacheBucketForLamp(
		std::int64_t x, std::int64_t z, std::uint8_t max_step)
{
	const auto hash = lightHash(x, z);
	std::uint8_t bucket = 1;
	for (int step = 2; step <= max_step; ++step) {
		if (hash % lightThin(step) != 0)
			break;
		bucket = static_cast<std::uint8_t>(step);
	}
	return bucket;
}

// Bucket of a building outline: the highest step at which it is either still drawn
// or its light is still kept. The light is chosen by the hash of the outline
// centre, so a building that is too small to be drawn can still be lit.
inline std::uint8_t cacheBucketForBuilding(double area, std::int32_t centre_x,
		std::int32_t centre_z, double min_cells, std::uint8_t max_step)
{
	return std::max(cacheBucketForArea(area, min_cells, max_step),
			cacheBucketForLamp(centre_x, centre_z, max_step));
}

} // namespace earth_far_osm
