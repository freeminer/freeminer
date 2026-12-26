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

// Reading and one-time build of the far OSM cache of a 1 degree grid tile. The
// cache is a directory of standard OSM PBF files, one per far mesh step.

#include <cstdint>
#include <optional>
#include <string>

#include "fm_earth_far_osm_cache.h"
#include "fm_earth_far_osm_shape.h"

namespace earth_far_osm
{
struct CacheStats
{
	std::uint64_t features{}; // records written
	std::uint64_t points{};	  // points written
	std::uint64_t bytes{};	  // size of the written cache files
	double seconds{};		  // wall time of the build
};

// Reads the OSM PBF file of one 1 degree grid tile and writes the base far OSM
// cache level (step 1) as a standard OSM PBF file into `output_dir`, which is
// created when needed. Every feature is written once with its highest visible
// step in the fm:bucket tag. `tile_lat0` and `tile_lon0` are the south west
// corner of the tile in degrees. Returns false and sets `error` when the data
// can not be read or written.
bool buildFarOsmCache(const std::string &pbf_path, const Projection &projection,
		double tile_lat0, double tile_lon0, const CacheInfo &info,
		const std::string &output_dir, CacheStats *stats, std::string *error);

// Derives the cumulative cache level `level` from `level - 1` by keeping only
// features whose fm:bucket is at least `level`. The new file is written beside
// the old levels and moved into place when complete. Level 1 comes from
// buildFarOsmCache, so `level` must be at least 2.
bool deriveFarOsmCacheLevel(const std::string &output_dir, std::uint8_t level,
		const Projection &projection, CacheStats *stats, std::string *error);

// Reads the header of a cache file. Returns nothing for a missing, damaged or
// stale file.
std::optional<CacheInfo> readCacheInfo(const std::string &path);

// Reads one cache PBF file into a tile. Missing ways, damaged tags and stale
// files are rejected. Returns false for a file that can not be used.
bool readFarOsmCache(const std::string &path, const Projection &projection, Tile &tile);
} // namespace earth_far_osm
