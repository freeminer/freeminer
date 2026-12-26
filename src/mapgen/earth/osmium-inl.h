#pragma once

#include <memory>
#include <string>
#include <tuple>

#include "mapgen/mapgen_earth.h"

class MapgenEarth;
class handler_i;

namespace earth_osmium_detail
{

std::shared_ptr<handler_i> make_handler(
		MapgenEarth *mg, const std::string &path, const std::string &bbox);

// Bounding box string "west,south,east,north" that names the cached extracts.
std::string bboxToString(const ll &start, const ll &end);
// The axis aligned tile of 1/div degrees that starts at the coordinate.
std::tuple<std::string, ll, ll> makeBbox(const ll &coord, int div);
// Ensures the 1-degree grid file covering the coordinate is downloaded. The
// file may still be missing when the download failed.
std::string gridFile(double lat, double lon);
// Creates the extract once. Returns false when osmium did not write it.
bool extractFile(const std::string &path_name, const std::string &bbox,
		const std::string &filename);

} // namespace earth_osmium_detail
