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

#include "config.h"
#include "fm_earth_far_osm_shape.h"

#include <memory>
#include <string>
#include "irr_v3d.h"

class MapgenEarth;
class Server;

// Server-side voxelizing of OSM buildings for the distant Earth mesh. Requested
// far blocks that have no merged world data are built from filtered building
// outlines in the background and stored in the regular far databases by step.
namespace earth_far_osm
{
// Schedules a far block for background generation. Missing blocks are requested
// again by the client from time to time, and a finished block is also queued for
// delivery to the clients that asked for it.
void requestBlock(
		MapgenEarth *mg, Server *server, const v3bpos_t &bpos, block_step_t step);

#if USE_OSMIUM
// Parses the building outlines of one OSM PBF extract into world nodes.
std::shared_ptr<const Tile> parseTile(
		const std::string &path, const Projection &projection);
#endif
}
