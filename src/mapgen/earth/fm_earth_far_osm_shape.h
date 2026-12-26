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

// Fast footprint voxelizing for the distant Earth mesh. Building outlines are
// extruded as solid cells without interiors, roofs or other small details.
// Everything here only depends on the standard library, so the geometry and the
// tag rules can be tested without a map generator or an OSM parser.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace earth_far_osm
{
inline constexpr int block_cells = 16;
inline constexpr std::size_t block_volume = block_cells * block_cells * block_cells;
inline constexpr double metres_per_level = 3.0;

// Underground filler, the cells around the terrain surface that the client still
// resolves through its climate fallback, open air, a building cell, and a road or
// water surface on the terrain.
enum class Cell : std::uint8_t
{
	Stone,
	Surface,
	Air,
	Building,
	Road,
	Water,
	// Land cover of OSM landuse and natural areas. Later kinds win over earlier
	// ones where areas overlap.
	Urban,
	Bare,
	Grass,
	Field,
	Forest,
	Sand,
	Rock,
	Ice,
	Snow
};

struct Point
{
	std::int64_t id{};
	std::int32_t x{}, z{};
};

// A point in world nodes with enough precision for line simplification.
struct PlanarPoint
{
	double x{}, z{};
};

// Squared distance from a point to the segment a-b.
inline double pointSegmentDistanceSq(
		const PlanarPoint &point, const PlanarPoint &a, const PlanarPoint &b)
{
	const double dx = b.x - a.x;
	const double dz = b.z - a.z;
	const double length_sq = dx * dx + dz * dz;
	if (!(length_sq > 0.0)) {
		const double px = point.x - a.x;
		const double pz = point.z - a.z;
		return px * px + pz * pz;
	}
	const double t = std::clamp(
			((point.x - a.x) * dx + (point.z - a.z) * dz) / length_sq, 0.0, 1.0);
	const double ex = point.x - (a.x + t * dx);
	const double ez = point.z - (a.z + t * dz);
	return ex * ex + ez * ez;
}

// Douglas-Peucker simplification. Returns the indices of the points to keep.
// A ring is simplified as a closed loop and keeps at least three points, a line
// keeps its two ends. The result falls back to the input when it would become
// degenerate.
inline std::vector<std::size_t> simplifyPolylineIndices(
		const std::vector<PlanarPoint> &points, double tolerance, bool ring,
		std::size_t minimum)
{
	std::vector<std::size_t> original(points.size());
	for (std::size_t i = 0; i < original.size(); ++i)
		original[i] = i;
	if (points.size() <= minimum)
		return original;

	std::vector<std::size_t> work;
	work.reserve(points.size() + 1);
	for (std::size_t i = 0; i < points.size(); ++i)
		work.push_back(i);
	if (ring)
		work.push_back(0);

	std::vector<bool> keep(work.size(), false);
	keep.front() = true;
	keep.back() = true;
	const double tolerance_sq = tolerance * tolerance;
	std::vector<std::pair<std::size_t, std::size_t>> stack{{0, work.size() - 1}};
	while (!stack.empty()) {
		const auto [first, last] = stack.back();
		stack.pop_back();
		if (last <= first + 1)
			continue;
		double best = -1.0;
		std::size_t best_index = first;
		for (std::size_t i = first + 1; i < last; ++i) {
			const double distance = pointSegmentDistanceSq(
					points[work[i]], points[work[first]], points[work[last]]);
			if (distance > best) {
				best = distance;
				best_index = i;
			}
		}
		if (best > tolerance_sq) {
			keep[best_index] = true;
			stack.emplace_back(first, best_index);
			stack.emplace_back(best_index, last);
		}
	}

	std::vector<std::size_t> result;
	result.reserve(work.size());
	for (std::size_t i = 0; i < work.size(); ++i)
		if (keep[i])
			result.push_back(work[i]);
	if (ring && !result.empty() && result.back() == 0)
		result.pop_back();
	if (result.size() < minimum)
		return original;
	return result;
}

struct Footprint
{
	std::int32_t min_x{}, min_z{}, max_x{}, max_z{};
	std::uint32_t first{}, count{};
	double area{};	 // outline area in square nodes
	double height{}; // above the terrain, in nodes
	// Towers stay visible at every step because of their height, not their area.
	bool always_visible{};
};

// What a linear feature draws on the terrain surface: a road, a wide paved
// airport strip, or a waterway that is not mapped as an area.
enum class Line : std::uint8_t
{
	Road,
	Strip,
	Water
};

// A linear feature as a polyline in world nodes.
struct Road
{
	std::int32_t min_x{}, min_z{}, max_x{}, max_z{};
	std::uint32_t first{}, count{};
	std::uint8_t rank{};
	// Half of the drawn width in nodes. Zero draws the line one cell wide.
	float half_width{};
	Line kind{};
	bool lit{};
};

// A mapped street lamp or traffic signal light.
struct Lamp
{
	std::int32_t x{}, z{};
};

// A land cover area such as a forest, a field or a residential zone.
struct LandArea
{
	Footprint ring;
	Cell kind{};
};

// One parsed extract tile with its building outlines, linear features, paved,
// water and land cover areas, and street lamps.
struct Tile
{
	std::vector<Point> points;
	std::vector<Footprint> footprints;
	std::vector<Road> roads;
	std::vector<Footprint> paved_areas;
	std::vector<Footprint> water_areas;
	std::vector<LandArea> land_areas;
	std::vector<Lamp> lamps;
	std::int32_t min_x{0}, min_z{0}, max_x{-1}, max_z{-1};
};

// A node id may only be written into a far block when it belongs to a registered
// node. Unregistered slots and the built-in air, ignore and unknown placeholders
// are drawn as unknown nodes on the client.
inline bool storableNodeName(std::string_view name)
{
	return !name.empty() && name != "unknown" && name != "ignore" && name != "air";
}

// Flat equirectangular projection of world nodes to longitude and latitude.
struct Projection
{
	double center_x{}, center_z{}, center_y{};
	double scale_x{1.0}, scale_z{1.0}, scale_y{1.0};
	// World nodes of one degree of longitude at the equator.
	double metres_per_degree{111319.48888888889};
};

// Longitude and latitude of world nodes for a flat projection.
inline double longitudeOf(const Projection &projection, double x)
{
	return x * projection.scale_x / projection.metres_per_degree + projection.center_x;
}

inline double latitudeOf(const Projection &projection, double z)
{
	return z * projection.scale_z / projection.metres_per_degree + projection.center_z;
}

// World node of a longitude or latitude, clipped to the node range.
inline std::int32_t degreeToNode(double degrees, double scale, double metres_per_degree)
{
	if (!(scale > 0.0) && !(scale < 0.0))
		return 0;
	const double nodes = std::llround(degrees * metres_per_degree / scale);
	constexpr double lowest = std::numeric_limits<std::int32_t>::min() + 1.0;
	constexpr double highest = std::numeric_limits<std::int32_t>::max() - 1.0;
	return static_cast<std::int32_t>(std::clamp(nodes, lowest, highest));
}

inline double heightScale(const Projection &projection)
{
	const double scale = std::abs(projection.scale_y);
	return scale > 0.0 ? scale : 1.0;
}

// The OSM tags that decide whether an element is voxelized and how tall it is.
struct HeightTags
{
	std::string_view type;
	std::string_view building;
	std::string_view part;
	std::string_view man_made;
	std::string_view location;
	std::string_view height;
	std::string_view building_height;
	std::string_view levels;
	std::string_view roof_levels;
	std::string_view roof_height;
	std::string_view roof_shape;
	std::string_view highway;
	std::string_view tunnel;
	std::string_view lit;
	std::string_view area;
	std::string_view aeroway;
	std::string_view natural;
	std::string_view waterway;
	std::string_view landuse;
	std::string_view leisure;
	std::string_view width;
	std::string_view crossing;
	std::string_view crossing_signals;
	std::string_view surface;
};

// Vehicle traffic lights and signalled pedestrian crossings are light points in
// the far mesh, like mapped street lamps.
inline bool isTrafficSignal(const HeightTags &tags)
{
	return tags.highway == "traffic_signals" || tags.crossing == "traffic_signals" ||
		   tags.crossing_signals == "yes";
}

inline constexpr std::size_t cellIndex(int x, int y, int z)
{
	return static_cast<std::size_t>((z * block_cells + y) * block_cells + x);
}

inline constexpr std::size_t columnIndex(int x, int z)
{
	return static_cast<std::size_t>(z * block_cells + x);
}

// Strongest night light on a cell or one of its six neighbours. Solid surfaces
// borrow the light of the air cells around them so they render bright faces.
inline std::uint8_t nearbyNightLight(
		const std::array<std::uint8_t, block_volume> &night_light, int x, int y, int z)
{
	const auto at = [&](int xx, int yy, int zz) -> std::uint8_t {
		if (xx < 0 || xx >= block_cells || yy < 0 || yy >= block_cells || zz < 0 ||
				zz >= block_cells)
			return 0;
		return night_light[cellIndex(xx, yy, zz)];
	};
	return std::max({at(x, y, z), at(x, y + 1, z), at(x, y - 1, z), at(x + 1, y, z),
			at(x - 1, y, z), at(x, y, z + 1), at(x, y, z - 1)});
}

inline std::int64_t floorDiv(std::int64_t value, std::int64_t divisor)
{
	const std::int64_t quotient = value / divisor;
	return value % divisor < 0 ? quotient - 1 : quotient;
}

inline bool startsWithNoCase(std::string_view text, std::string_view prefix)
{
	if (text.size() < prefix.size())
		return false;
	for (std::size_t i = 0; i < prefix.size(); ++i) {
		const auto lower = [](char c) {
			return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		};
		if (lower(text[i]) != prefix[i])
			return false;
	}
	return true;
}

// OSM lengths such as "12", "12 m", "12,5", "~12", "40 ft" or "30'" in metres.
inline std::optional<double> parseMeters(std::string_view text)
{
	std::string buffer{text};
	std::size_t begin = 0;
	while (begin < buffer.size() &&
			(std::isspace(static_cast<unsigned char>(buffer[begin])) ||
					buffer[begin] == '~' || buffer[begin] == '>' ||
					buffer[begin] == '<' || buffer[begin] == '+'))
		++begin;
	buffer.erase(0, begin);
	// Imported height tags often use a decimal comma.
	if (const auto comma = buffer.find(',');
			comma != std::string::npos && buffer.find('.') == std::string::npos &&
			comma + 1 < buffer.size() &&
			std::isdigit(static_cast<unsigned char>(buffer[comma + 1])))
		buffer[comma] = '.';

	char *end = nullptr;
	const double value = std::strtod(buffer.c_str(), &end);
	if (end == buffer.c_str() || !std::isfinite(value) || value <= 0.0 || value > 10000.0)
		return std::nullopt;
	while (*end == ' ' || *end == '\t')
		++end;
	const std::string_view rest{end};
	if (!rest.empty() && (rest.front() == '\'' || startsWithNoCase(rest, "ft") ||
								 startsWithNoCase(rest, "feet")))
		return value * 0.3048;
	return value;
}

inline bool isBuilding(const HeightTags &tags)
{
	if (tags.location == "underground")
		return false;
	const auto yes = [](std::string_view value) {
		return !value.empty() && value != "no";
	};
	if (yes(tags.building) || yes(tags.part))
		return true;
	// Terminals and hangars are buildings even without a building tag.
	return tags.aeroway == "terminal" || tags.aeroway == "hangar";
}

inline bool isTower(const HeightTags &tags)
{
	static constexpr std::string_view kinds[]{"tower", "communications_tower", "mast",
			"chimney", "water_tower", "lighthouse", "wind_turbine", "monitoring_tower",
			"antenna", "cooling_tower"};
	if (tags.aeroway == "tower")
		return true;
	return std::find(std::begin(kinds), std::end(kinds), tags.man_made) !=
		   std::end(kinds);
}

inline double defaultLevels(std::string_view kind)
{
	static constexpr std::string_view low[]{"garage", "garages", "shed", "hut", "carport",
			"roof", "toilet", "cabin", "barn", "outbuilding", "service", "parking",
			"kiosk", "stable", "sty", "doghouse", "greenhouse", "storage_tank"};
	static constexpr std::string_view tall[]{"apartments", "office", "commercial",
			"hotel", "retail", "industrial", "warehouse", "hospital", "university",
			"school", "dormitory", "residential", "cathedral", "church", "mosque",
			"temple", "synagogue", "terminal"};
	if (std::find(std::begin(low), std::end(low), kind) != std::end(low))
		return 1.0;
	if (std::find(std::begin(tall), std::end(tall), kind) != std::end(tall))
		return 5.0;
	return 2.0;
}

// Wall and roof height of a building in metres. Tagged heights win, then the
// number of levels, and otherwise a default that depends on the building kind.
inline double heightMeters(const HeightTags &tags)
{
	if (const auto height = parseMeters(tags.height))
		return *height;
	if (const auto height = parseMeters(tags.building_height))
		return *height;

	double roof = 2.0;
	if (tags.roof_shape == "flat")
		roof = 0.0;
	else if (const auto height = parseMeters(tags.roof_height))
		roof = *height;
	else if (const auto levels = parseMeters(tags.roof_levels))
		roof = *levels * metres_per_level;

	// Towers without height information are still clearly taller than buildings.
	if (isTower(tags))
		return 30.0;

	const auto kind = !tags.part.empty()	   ? tags.part
					  : !tags.building.empty() ? tags.building
											   : tags.aeroway;
	const auto levels = parseMeters(tags.levels).value_or(defaultLevels(kind));
	return std::min(1000.0, levels * metres_per_level + roof);
}

inline bool visibleAtStep(const Footprint &footprint, std::int64_t cell, double min_cells)
{
	return footprint.always_visible ||
		   footprint.area >=
				   min_cells * static_cast<double>(cell) * static_cast<double>(cell);
}

inline bool closedRing(const Point *ring, std::size_t count)
{
	if (count < 3)
		return false;
	const auto &first = ring[0];
	const auto &last = ring[count - 1];
	return first.id == last.id || (first.x == last.x && first.z == last.z);
}

// Outline area in square nodes. The orientation of the ring does not matter.
inline double ringArea(const Point *ring, std::size_t count)
{
	if (count < 3)
		return 0.0;
	double sum = 0.0;
	for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
		sum += double(ring[j].x) * double(ring[i].z) -
			   double(ring[i].x) * double(ring[j].z);
	}
	return std::abs(sum) * 0.5;
}

// Removes a repeated closing node, so that consecutive points always form edges.
inline void openRing(std::vector<Point> &ring)
{
	while (ring.size() > 2 &&
			(ring.front().id == ring.back().id ||
					(ring.front().x == ring.back().x && ring.front().z == ring.back().z)))
		ring.pop_back();
}

// Joins open way pieces that share end nodes into closed rings. Pieces that are
// already closed are kept, and pieces that cannot be closed are dropped.
template <typename Ring>
inline std::vector<Ring> assembleRings(std::vector<Ring> &&pieces)
{
	std::vector<Ring> rings;
	std::vector<bool> used(pieces.size());
	for (std::size_t i = 0; i < pieces.size(); ++i) {
		const auto &piece = pieces[i];
		if (piece.size() < 3 || !closedRing(piece.data(), piece.size()))
			continue;
		rings.push_back(std::move(pieces[i]));
		used[i] = true;
	}
	for (std::size_t i = 0; i < pieces.size(); ++i) {
		if (used[i] || pieces[i].size() < 2)
			continue;
		Ring chain = std::move(pieces[i]);
		used[i] = true;
		bool extended = true;
		while (!closedRing(chain.data(), chain.size()) && extended) {
			extended = false;
			for (std::size_t j = 0; j < pieces.size(); ++j) {
				if (used[j] || pieces[j].size() < 2)
					continue;
				auto &piece = pieces[j];
				// Grow the chain at its end, or at its start when the piece only
				// matches there. The shared end node is not repeated.
				if (piece.front().id == chain.back().id) {
					chain.insert(chain.end(), piece.begin() + 1, piece.end());
				} else if (piece.back().id == chain.back().id) {
					chain.insert(chain.end(), piece.rbegin() + 1, piece.rend());
				} else if (piece.back().id == chain.front().id) {
					chain.insert(chain.begin(), piece.begin(), piece.end() - 1);
				} else if (piece.front().id == chain.front().id) {
					chain.insert(chain.begin(), piece.rbegin(), piece.rend() - 1);
				} else {
					continue;
				}
				used[j] = true;
				extended = true;
				break;
			}
		}
		if (closedRing(chain.data(), chain.size()))
			rings.push_back(std::move(chain));
	}
	return rings;
}

// Sample Y of the lowest possible terrain surface cell. Far cells end at their
// sampled Y and expand downwards, so this is the cell that contains the ground.
inline std::int64_t surfaceCellSample(double surface, std::int64_t cell)
{
	return std::floor(surface / static_cast<double>(cell)) * static_cast<double>(cell);
}

// Fills the block with terrain: stone below the surface cell, the two cells
// around the ground for the client's climate fallback, and air above them.
// `ground` returns the terrain node Y for a world X/Z cell sample; a value that
// is not finite marks a column without terrain data.
template <typename Ground>
inline void fillTerrain(std::int64_t origin_x, std::int64_t origin_y,
		std::int64_t origin_z, std::int64_t cell, Ground &&ground,
		std::array<Cell, block_volume> &cells)
{
	cells.fill(Cell::Air);
	for (int z = 0; z < block_cells; ++z) {
		for (int x = 0; x < block_cells; ++x) {
			const double surface = ground(origin_x + x * cell, origin_z + z * cell);
			if (!std::isfinite(surface))
				continue;
			const auto ground_cell =
					static_cast<std::int64_t>(surfaceCellSample(surface, cell));
			for (int y = 0; y < block_cells; ++y) {
				const std::int64_t sample = origin_y + y * cell;
				if (sample < ground_cell)
					cells[cellIndex(x, y, z)] = Cell::Stone;
				else if (sample < ground_cell + 2 * cell)
					cells[cellIndex(x, y, z)] = Cell::Surface;
			}
		}
	}
}

// Calls visit(column, row) for every cell of the block whose centre lies inside
// the ring. Points are world nodes and the first cell of the block starts at
// origin.
template <typename Visit>
inline void rasterizeRing(const Point *ring, std::size_t count, std::int64_t origin_x,
		std::int64_t origin_z, std::int64_t cell, Visit &&visit)
{
	if (count < 3 || cell <= 0)
		return;
	std::int64_t min_z = ring[0].z, max_z = ring[0].z;
	for (std::size_t i = 1; i < count; ++i) {
		min_z = std::min<std::int64_t>(min_z, ring[i].z);
		max_z = std::max<std::int64_t>(max_z, ring[i].z);
	}
	// Only rows whose centre line can cross the ring need an intersection test.
	const std::int64_t first_row =
			std::max<std::int64_t>(0, floorDiv(min_z - origin_z, cell) - 1);
	const std::int64_t last_row =
			std::min<std::int64_t>(block_cells - 1, floorDiv(max_z - origin_z, cell) + 1);
	std::vector<double> crossings;
	for (std::int64_t row = first_row; row <= last_row; ++row) {
		const double z = static_cast<double>(origin_z) + (row + 0.5) * cell;
		crossings.clear();
		for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
			const auto &a = ring[j];
			const auto &b = ring[i];
			if ((a.z > z) != (b.z > z))
				crossings.push_back(
						a.x + (z - a.z) / static_cast<double>(b.z - a.z) * (b.x - a.x));
		}
		if (crossings.size() < 2)
			continue;
		std::sort(crossings.begin(), crossings.end());
		for (std::size_t k = 0; k + 1 < crossings.size(); k += 2) {
			// Centres at origin + (column + 0.5) * cell inside [from, to).
			const auto column_at = [&](double limit) {
				return static_cast<std::int64_t>(
						std::ceil((limit - origin_x) / static_cast<double>(cell) - 0.5));
			};
			std::int64_t column = std::max<std::int64_t>(0, column_at(crossings[k]));
			const std::int64_t end =
					std::min<std::int64_t>(block_cells, column_at(crossings[k + 1]));
			for (; column < end; ++column)
				visit(static_cast<int>(column), static_cast<int>(row));
		}
	}
}

// Extrudes every footprint that is large enough for this step from the terrain
// surface cell up to its height. Several calls with different point lists can
// add to the same block. Returns true when a building cell was placed.
template <typename Ground>
inline bool voxelizeFootprints(const std::vector<Footprint> &footprints,
		const std::vector<Point> &points, std::int64_t origin_x, std::int64_t origin_y,
		std::int64_t origin_z, std::int64_t cell, double min_cells, Ground &&ground,
		std::array<Cell, block_volume> &cells)
{
	bool any_building = false;
	const std::int64_t side = block_cells * cell;
	std::array<std::uint16_t, block_cells> covered{};
	std::array<double, block_cells * block_cells> heights{};
	std::array<bool, block_cells * block_cells> heights_ready{};
	for (const auto &footprint : footprints) {
		if (!(footprint.height > 0.0) || footprint.count < 3 ||
				footprint.first > points.size() ||
				footprint.count > points.size() - footprint.first)
			continue;
		if (footprint.max_x < origin_x || footprint.min_x >= origin_x + side ||
				footprint.max_z < origin_z || footprint.min_z >= origin_z + side)
			continue;
		if (!visibleAtStep(footprint, cell, min_cells))
			continue;

		covered.fill(0);
		std::size_t hit = 0;
		const Point *ring = points.data() + footprint.first;
		rasterizeRing(ring, footprint.count, origin_x, origin_z, cell,
				[&](int column, int row) {
					covered[row] |= static_cast<std::uint16_t>(1u << column);
					++hit;
				});
		if (!hit) {
			// A kept outline that is thinner than a cell still occupies the cell
			// around its centre, so it does not disappear between cell centres.
			const std::int64_t centre_x =
					(std::int64_t(footprint.min_x) + footprint.max_x) / 2;
			const std::int64_t centre_z =
					(std::int64_t(footprint.min_z) + footprint.max_z) / 2;
			const auto column = floorDiv(centre_x - origin_x, cell);
			const auto row = floorDiv(centre_z - origin_z, cell);
			if (column >= 0 && column < block_cells && row >= 0 && row < block_cells) {
				covered[row] |= static_cast<std::uint16_t>(1u << column);
				hit = 1;
			}
		}
		if (!hit)
			continue;
		for (int z = 0; z < block_cells; ++z) {
			if (!covered[z])
				continue;
			for (int x = 0; x < block_cells; ++x) {
				if (!(covered[z] & (1u << x)))
					continue;
				const auto index = columnIndex(x, z);
				if (!heights_ready[index]) {
					heights[index] = ground(origin_x + x * cell, origin_z + z * cell);
					heights_ready[index] = true;
				}
				const double surface = heights[index];
				if (!std::isfinite(surface))
					continue;
				// The terrain surface cell of the column contains the ground. The
				// building stands on it and rises ceil(height / cell) cells, so it
				// is never flattened into the terrain and never more than one cell
				// too tall.
				const auto surface_cell = floorDiv(
						static_cast<std::int64_t>(surfaceCellSample(surface, cell)) -
								origin_y,
						cell);
				const auto cells_high = static_cast<std::int64_t>(
						std::ceil(footprint.height / static_cast<double>(cell)));
				std::int64_t y = std::max<std::int64_t>(0, surface_cell + 1);
				const std::int64_t top = surface_cell + 1 + cells_high;
				for (; y < block_cells && y < top; ++y) {
					cells[cellIndex(x, static_cast<int>(y), z)] = Cell::Building;
					any_building = true;
				}
			}
		}
	}
	return any_building;
}

// Importance of a drivable highway for the far mesh, from 0 for service roads up
// to 5 for motorways. Paths, cycleways, proposed roads and other values are not
// drawn.
inline std::optional<std::uint8_t> roadRank(std::string_view highway)
{
	struct Kind
	{
		std::string_view name;
		std::uint8_t rank;
	};
	static constexpr Kind kinds[]{{"service", 0}, {"residential", 1}, {"unclassified", 1},
			{"living_street", 1}, {"pedestrian", 1}, {"road", 1}, {"tertiary", 2},
			{"tertiary_link", 2}, {"secondary", 3}, {"secondary_link", 3}, {"primary", 4},
			{"primary_link", 4}, {"trunk", 5}, {"trunk_link", 5}, {"motorway", 5},
			{"motorway_link", 5}};
	for (const auto &kind : kinds) {
		if (kind.name == highway)
			return kind.rank;
	}
	return std::nullopt;
}

// The smallest highway rank that is still drawn at a far mesh step. A finer
// street grid would merge into slabs inside coarse cells.
inline constexpr std::uint8_t minRoadRank(int step)
{
	if (step <= 2)
		return 1;
	if (step == 3)
		return 2;
	if (step == 4)
		return 3;
	if (step <= 6)
		return 4;
	return 5;
}

// A highway that is drawn at the far mesh: drivable, no tunnel and no area.
inline std::optional<std::uint8_t> drawableRoadRank(const HeightTags &tags)
{
	const auto rank = roadRank(tags.highway);
	if (!rank || tags.area == "yes")
		return std::nullopt;
	const auto tunnel = tags.tunnel;
	if (!tunnel.empty() && tunnel != "no")
		return std::nullopt;
	return rank;
}

inline bool isLitRoad(const HeightTags &tags)
{
	const auto lit = tags.lit;
	return !lit.empty() && lit != "no" && lit != "unlit";
}

// Width in metres of a linear airport strip, or nothing for other ways. Runways
// and taxiways are long enough to be seen from every distance.
inline std::optional<double> airportStripWidth(const HeightTags &tags)
{
	double fallback = 0.0;
	if (tags.aeroway == "runway")
		fallback = 45.0;
	else if (tags.aeroway == "taxiway")
		fallback = 23.0;
	else
		return std::nullopt;
	return parseMeters(tags.width).value_or(fallback);
}

// Importance of a linear waterway and its default width in metres. Rivers stay
// visible at every step, smaller waterways only at fine steps. Culverted
// waterways are tunnels and are not drawn.
inline std::optional<std::pair<std::uint8_t, double>> waterwayLine(const HeightTags &tags)
{
	const auto tunnel = tags.tunnel;
	if (!tunnel.empty() && tunnel != "no")
		return std::nullopt;
	const auto waterway = tags.waterway;
	if (waterway == "river")
		return std::pair{std::uint8_t{5}, 30.0};
	if (waterway == "canal")
		return std::pair{std::uint8_t{2}, 15.0};
	if (waterway == "stream")
		return std::pair{std::uint8_t{1}, 4.0};
	if (waterway == "ditch" || waterway == "drain")
		return std::pair{std::uint8_t{0}, 2.0};
	return std::nullopt;
}

// Airport aprons are large paved areas.
inline bool isPavedArea(const HeightTags &tags)
{
	return tags.aeroway == "apron";
}

// Water areas: lakes, ponds, wide rivers, reservoirs, basins and docks.
inline bool isWaterArea(const HeightTags &tags)
{
	return tags.natural == "water" || tags.waterway == "riverbank" ||
		   tags.waterway == "dock" || tags.landuse == "reservoir" ||
		   tags.landuse == "basin" || (tags.waterway == "river" && tags.area == "yes");
}

inline bool isLandCell(Cell cell)
{
	return cell >= Cell::Urban && cell <= Cell::Snow;
}

// Land cover of an OSM area. Fields, meadows, parks and wetlands are told apart
// from forests, bare ground, sand, rock, ice and built-up zones.
inline std::optional<Cell> landCover(const HeightTags &tags)
{
	const auto natural = tags.natural;
	if (natural == "wood")
		return Cell::Forest;
	if (natural == "desert" || natural == "sand" || natural == "beach")
		return Cell::Sand;
	if (natural == "bare_rock" || natural == "scree" || natural == "shingle")
		return Cell::Rock;
	if (natural == "glacier" || natural == "ice")
		return Cell::Ice;
	if (natural == "snow")
		return Cell::Snow;
	if (natural == "mud")
		return Cell::Bare;
	if (natural == "grassland" || natural == "heath" || natural == "scrub" ||
			natural == "wetland")
		return Cell::Grass;

	const auto landuse = tags.landuse;
	if (landuse == "forest" || landuse == "orchard")
		return Cell::Forest;
	if (landuse == "farmland" || landuse == "vineyard" || landuse == "allotments" ||
			landuse == "greenhouse_horticulture")
		return Cell::Field;
	if (landuse == "meadow" || landuse == "grass" || landuse == "greenfield" ||
			landuse == "village_green" || landuse == "recreation_ground" ||
			landuse == "wetland")
		return Cell::Grass;
	if (landuse == "residential" || landuse == "commercial" || landuse == "industrial" ||
			landuse == "retail" || landuse == "railway")
		return Cell::Urban;
	if (landuse == "construction" || landuse == "landfill" || landuse == "brownfield" ||
			landuse == "farmyard")
		return Cell::Bare;
	if (landuse == "quarry")
		return Cell::Rock;
	if (landuse == "glacier")
		return Cell::Ice;
	if (landuse == "cemetery")
		return Cell::Grass;

	const auto leisure = tags.leisure;
	if (leisure == "park" || leisure == "garden" || leisure == "golf_course" ||
			leisure == "playground" || leisure == "pitch")
		return Cell::Grass;

	// An aerodrome is mostly open airfield ground around its paved strips.
	if (tags.aeroway == "aerodrome")
		return Cell::Grass;

	// Closed areas that only carry a surface tag, such as plazas and tracks.
	const auto surface = tags.surface;
	if (surface == "sand")
		return Cell::Sand;
	if (surface == "snow")
		return Cell::Snow;
	if (surface == "ice")
		return Cell::Ice;
	if (surface == "grass" || surface == "grass_paver")
		return Cell::Grass;
	if (surface == "dirt" || surface == "earth" || surface == "soil" ||
			surface == "mud" || surface == "ground")
		return Cell::Bare;
	if (surface == "rock" || surface == "stone" || surface == "bedrock" ||
			surface == "gravel" || surface == "fine_gravel" || surface == "pebblestone")
		return Cell::Rock;
	if (surface == "asphalt" || surface == "concrete" || surface == "paved" ||
			surface == "paving_stones" || surface == "sett" || surface == "cobblestone" ||
			surface == "metal" || surface == "wood")
		return Cell::Urban;
	return std::nullopt;
}

// Orders land areas so that the one claiming a cell first is the most specific:
// a higher priority kind first, and a smaller area before a larger one.
inline void sortLandAreas(std::vector<LandArea> &areas)
{
	std::sort(areas.begin(), areas.end(), [](const LandArea &a, const LandArea &b) {
		if (a.kind != b.kind)
			return a.kind > b.kind;
		return a.ring.area < b.ring.area;
	});
}

// Calls visit(column, row) for every cell of the block that the line between two
// world nodes runs through. Cells that the line only clips at a corner are left
// out, so the line stays one cell wide. `covered` remembers the visited cells of
// the whole polyline.
template <typename Visit>
inline void rasterizeLine(std::int64_t from_x, std::int64_t from_z, std::int64_t to_x,
		std::int64_t to_z, std::int64_t origin_x, std::int64_t origin_z,
		std::int64_t cell, std::array<std::uint16_t, block_cells> &covered, Visit &&visit)
{
	const double dx = static_cast<double>(to_x - from_x);
	const double dz = static_cast<double>(to_z - from_z);
	const double length = std::hypot(dx, dz);
	if (!(length > 0.0))
		return;
	// The shortest run inside a cell that still counts as passing through it.
	const double least_run = std::min(static_cast<double>(cell) * 0.25, length * 0.5);

	// The line can only change its cell where it crosses a cell border of the block.
	std::vector<double> crossings{0.0, 1.0};
	if (dx != 0.0) {
		for (std::int64_t k = 0; k <= block_cells; ++k)
			crossings.push_back((static_cast<double>(origin_x + k * cell) - from_x) / dx);
	}
	if (dz != 0.0) {
		for (std::int64_t k = 0; k <= block_cells; ++k)
			crossings.push_back((static_cast<double>(origin_z + k * cell) - from_z) / dz);
	}
	std::sort(crossings.begin(), crossings.end());
	for (std::size_t i = 0; i + 1 < crossings.size(); ++i) {
		const double from = std::max(0.0, crossings[i]);
		const double to = std::min(1.0, crossings[i + 1]);
		if (to <= from || (to - from) * length < least_run)
			continue;
		const double middle = (from + to) * 0.5;
		const auto x = std::llround(from_x + dx * middle);
		const auto z = std::llround(from_z + dz * middle);
		const auto column = floorDiv(x - origin_x, cell);
		const auto row = floorDiv(z - origin_z, cell);
		if (column < 0 || column >= block_cells || row < 0 || row >= block_cells)
			continue;
		const auto bit = static_cast<std::uint16_t>(1u << column);
		if (covered[row] & bit)
			continue;
		covered[row] |= bit;
		visit(static_cast<int>(column), static_cast<int>(row));
	}
}

// Index of the terrain surface cell of a column, or -1 when it is outside of the
// block. The client draws the terrain surface in the cell that contains the
// ground, or in the cell above it when `surface_round_up` is set.
inline std::int64_t surfaceCell(
		double surface, std::int64_t origin_y, std::int64_t cell, bool surface_round_up)
{
	const auto ground_cell = static_cast<std::int64_t>(surfaceCellSample(surface, cell));
	// A ground level exactly on a cell border lies in the upper cell.
	const bool on_border = static_cast<double>(ground_cell) == surface;
	const std::int64_t offset = (surface_round_up && !on_border) ? 1 : 0;
	const std::int64_t y = floorDiv(ground_cell - origin_y, cell) + offset;
	return y < 0 || y >= block_cells ? -1 : y;
}

// Marks the cells of the block whose centre lies within the reach of the line
// between two world nodes. The reach is at least half a cell, so the strip never
// breaks up.
inline void rasterizeBand(std::int64_t from_x, std::int64_t from_z, std::int64_t to_x,
		std::int64_t to_z, double half_width, std::int64_t origin_x,
		std::int64_t origin_z, std::int64_t cell,
		std::array<std::uint16_t, block_cells> &covered)
{
	const double dx = static_cast<double>(to_x - from_x);
	const double dz = static_cast<double>(to_z - from_z);
	const double length_squared = dx * dx + dz * dz;
	const double reach = std::max(half_width, static_cast<double>(cell) * 0.5);
	const double side = static_cast<double>(block_cells) * cell;

	// The line can not reach the block.
	if (std::max(from_x, to_x) + reach < origin_x ||
			std::min(from_x, to_x) - reach >= origin_x + side ||
			std::max(from_z, to_z) + reach < origin_z ||
			std::min(from_z, to_z) - reach >= origin_z + side)
		return;

	// Only cells inside the segment box grown by the reach can be reached.
	const auto first = [&](std::int64_t low, std::int64_t origin) {
		return std::clamp<std::int64_t>(
				floorDiv(static_cast<std::int64_t>(std::floor(low - reach)) - origin,
						cell),
				0, block_cells - 1);
	};
	const auto last = [&](std::int64_t high, std::int64_t origin) {
		return std::clamp<std::int64_t>(
				floorDiv(static_cast<std::int64_t>(std::ceil(high + reach)) - origin,
						cell),
				0, block_cells - 1);
	};
	const auto first_column = first(std::min(from_x, to_x), origin_x);
	const auto last_column = last(std::max(from_x, to_x), origin_x);
	const auto first_row = first(std::min(from_z, to_z), origin_z);
	const auto last_row = last(std::max(from_z, to_z), origin_z);
	for (auto row = first_row; row <= last_row; ++row) {
		const double z = static_cast<double>(origin_z) + (row + 0.5) * cell;
		for (auto column = first_column; column <= last_column; ++column) {
			const auto bit = static_cast<std::uint16_t>(1u << column);
			if (covered[row] & bit)
				continue;
			const double x = static_cast<double>(origin_x) + (column + 0.5) * cell;
			// Distance of the cell centre to the segment.
			const double t =
					length_squared > 0.0
							? std::clamp(((x - from_x) * dx + (z - from_z) * dz) /
												 length_squared,
									  0.0, 1.0)
							: 0.0;
			if (std::hypot(x - (from_x + dx * t), z - (from_z + dz * t)) > reach + 1e-6)
				continue;
			covered[row] |= bit;
		}
	}
}

// Paints the terrain surface cells of the visited columns. Only cells that the
// client would otherwise fill with terrain surface are painted. Returns true
// when a cell was painted.
template <typename Ground>
inline bool paintSurfaceCells(const std::array<std::uint16_t, block_cells> &covered,
		std::int64_t origin_x, std::int64_t origin_y, std::int64_t origin_z,
		std::int64_t cell, bool surface_round_up, Ground &&ground, Cell paint,
		std::array<Cell, block_volume> &cells)
{
	bool any_painted = false;
	for (int z = 0; z < block_cells; ++z) {
		if (!covered[z])
			continue;
		for (int x = 0; x < block_cells; ++x) {
			if (!(covered[z] & (1u << x)))
				continue;
			const double surface = ground(origin_x + x * cell, origin_z + z * cell);
			if (!std::isfinite(surface))
				continue;
			const auto y = surfaceCell(surface, origin_y, cell, surface_round_up);
			if (y < 0)
				continue;
			auto &value = cells[cellIndex(x, static_cast<int>(y), z)];
			if (value != Cell::Surface)
				continue;
			value = paint;
			any_painted = true;
		}
	}
	return any_painted;
}

// Paints every line of the requested kind that is important enough for this step
// onto the terrain surface cells of the block. Building cells are kept. Returns
// true when a cell was painted.
template <typename Ground>
inline bool voxelizeRoads(const std::vector<Road> &roads,
		const std::vector<Point> &points, std::int64_t origin_x, std::int64_t origin_y,
		std::int64_t origin_z, std::int64_t cell, std::uint8_t min_rank,
		bool surface_round_up, Ground &&ground, std::array<Cell, block_volume> &cells,
		Line kind = Line::Road)
{
	bool any_painted = false;
	const std::int64_t side = block_cells * cell;
	std::array<std::uint16_t, block_cells> covered{};
	const Cell paint = kind == Line::Water ? Cell::Water : Cell::Road;
	for (const auto &road : roads) {
		if (road.kind != kind || road.rank < min_rank || road.count < 2 ||
				road.first > points.size() || road.count > points.size() - road.first)
			continue;
		const double reach =
				std::max<double>(road.half_width, static_cast<double>(cell) * 0.5);
		if (road.max_x + reach < origin_x || road.min_x - reach >= origin_x + side ||
				road.max_z + reach < origin_z || road.min_z - reach >= origin_z + side)
			continue;

		covered.fill(0);
		const Point *line = points.data() + road.first;
		for (std::uint32_t i = 1; i < road.count; ++i) {
			const auto &a = line[i - 1];
			const auto &b = line[i];
			if (road.half_width > 0.0f) {
				rasterizeBand(a.x, a.z, b.x, b.z, road.half_width, origin_x, origin_z,
						cell, covered);
				continue;
			}
			// Segments that can not reach a cell of the block are skipped.
			if (std::max(a.x, b.x) < origin_x || std::min(a.x, b.x) >= origin_x + side ||
					std::max(a.z, b.z) < origin_z ||
					std::min(a.z, b.z) >= origin_z + side)
				continue;
			rasterizeLine(a.x, a.z, b.x, b.z, origin_x, origin_z, cell, covered,
					[](int, int) {});
		}
		any_painted = paintSurfaceCells(covered, origin_x, origin_y, origin_z, cell,
							  surface_round_up, ground, paint, cells) ||
					  any_painted;
	}
	return any_painted;
}

// Paints every area that is large enough for this step onto the terrain surface
// cells of the block. Building cells are kept. Returns true when a cell was
// painted.
template <typename Ground>
inline bool voxelizeAreas(const std::vector<Footprint> &areas,
		const std::vector<Point> &points, std::int64_t origin_x, std::int64_t origin_y,
		std::int64_t origin_z, std::int64_t cell, double min_cells, bool surface_round_up,
		Ground &&ground, std::array<Cell, block_volume> &cells, Cell paint)
{
	bool any_painted = false;
	const std::int64_t side = block_cells * cell;
	std::array<std::uint16_t, block_cells> covered{};
	for (const auto &area : areas) {
		if (area.count < 3 || area.first > points.size() ||
				area.count > points.size() - area.first)
			continue;
		if (area.max_x < origin_x || area.min_x >= origin_x + side ||
				area.max_z < origin_z || area.min_z >= origin_z + side)
			continue;
		if (!visibleAtStep(area, cell, min_cells))
			continue;
		covered.fill(0);
		const Point *ring = points.data() + area.first;
		rasterizeRing(
				ring, area.count, origin_x, origin_z, cell, [&](int column, int row) {
					covered[row] |= static_cast<std::uint16_t>(1u << column);
				});
		any_painted = paintSurfaceCells(covered, origin_x, origin_y, origin_z, cell,
							  surface_round_up, ground, paint, cells) ||
					  any_painted;
	}
	return any_painted;
}

// Paints the land cover of every area that is large enough for this step onto the
// terrain surface cells of the block. The areas are expected in the order of
// sortLandAreas, and a cell is claimed only once, so roads, water and paved areas
// that were painted before are kept. Returns true when a cell was painted.
template <typename Ground>
inline bool voxelizeLand(const std::vector<LandArea> &areas,
		const std::vector<Point> &points, std::int64_t origin_x, std::int64_t origin_y,
		std::int64_t origin_z, std::int64_t cell, double min_cells, bool surface_round_up,
		Ground &&ground, std::array<Cell, block_volume> &cells)
{
	bool any_painted = false;
	const std::int64_t side = block_cells * cell;
	std::array<std::uint16_t, block_cells> covered{};
	for (const auto &area : areas) {
		const auto &ring = area.ring;
		if (ring.count < 3 || ring.first > points.size() ||
				ring.count > points.size() - ring.first)
			continue;
		if (ring.max_x < origin_x || ring.min_x >= origin_x + side ||
				ring.max_z < origin_z || ring.min_z >= origin_z + side)
			continue;
		if (!visibleAtStep(ring, cell, min_cells))
			continue;
		covered.fill(0);
		const Point *points_of_ring = points.data() + ring.first;
		rasterizeRing(points_of_ring, ring.count, origin_x, origin_z, cell,
				[&](int column, int row) {
					covered[row] |= static_cast<std::uint16_t>(1u << column);
				});
		any_painted = paintSurfaceCells(covered, origin_x, origin_y, origin_z, cell,
							  surface_round_up, ground, area.kind, cells) ||
					  any_painted;
	}
	return any_painted;
}

// A light point of the far mesh, in world nodes.
struct FarLight
{
	std::int64_t x{}, y{}, z{};
	std::uint8_t level{};
	bool building{};
};

// Street lamps, traffic signals and building lights are as bright as the near
// mesh light sources they stand in for.
inline constexpr std::uint8_t street_light_level = 14;
inline constexpr std::uint8_t building_light_level = 14;

// Street lights are placed along lit roads this many metres apart.
inline constexpr double lamp_spacing_metres = 25.0;
// Height of a street light above the ground, in metres.
inline constexpr double lamp_height_metres = 5.0;
// At most this many light points are kept in one far block.
inline constexpr std::size_t lights_per_block = 512;

// Deterministic hash of a world position. A light whose hash is divisible by a
// coarse share stays divisible by every finer share, so the same lights are kept
// when the view changes to another step.
inline std::uint64_t lightHash(std::int64_t x, std::int64_t z)
{
	std::uint64_t hash = 0xcbf29ce484222325ULL;
	for (const std::int64_t value : {x, z}) {
		for (int byte = 0; byte < 8; ++byte) {
			hash ^= static_cast<std::uint8_t>(value >> (8 * byte));
			hash *= 0x100000001b3ULL;
		}
	}
	return hash ^ (hash >> 32);
}

// Share of the lights that is kept at a far mesh step. Half of them per step from
// step 4 on keeps the glow of a city visible while the cells grow: quartering them
// emptied whole cities at the coarse steps.
inline constexpr std::uint64_t lightThin(int step)
{
	const int growth = std::clamp(step - 3, 0, 12);
	return std::uint64_t{1} << growth;
}

// Collects the light points of the block: mapped street lamps and traffic
// signals, street lights along lit roads, and one light above every building
// whose position hash passes
// the thinning of the step. A building is lit whether or not it is still drawn at
// that step, so a city keeps its glow at coarse steps. A metre is given in world
// nodes, separately for the horizontal and the vertical scale.
template <typename Ground>
inline void collectLights(const std::vector<Footprint> &footprints,
		const std::vector<Road> &roads, const std::vector<Lamp> &lamps,
		const std::vector<Point> &points, std::int64_t origin_x, std::int64_t origin_z,
		std::int64_t cell, double min_cells, std::uint8_t min_rank, int step,
		double horizontal_metre, double vertical_metre, Ground &&ground,
		std::vector<FarLight> &lights)
{
	const std::int64_t side = block_cells * cell;
	const auto inside = [&](std::int64_t x, std::int64_t z) {
		return x >= origin_x && x < origin_x + side && z >= origin_z &&
			   z < origin_z + side;
	};
	const auto thin = lightThin(step);
	const auto add_lamp = [&](std::int64_t x, std::int64_t z) {
		if (!inside(x, z) || lightHash(x, z) % thin != 0)
			return;
		const double surface = ground(x, z);
		if (!std::isfinite(surface))
			return;
		lights.push_back(
				FarLight{x, std::llround(surface + lamp_height_metres * vertical_metre),
						z, street_light_level, false});
	};

	for (const auto &lamp : lamps)
		add_lamp(lamp.x, lamp.z);

	const double spacing = lamp_spacing_metres * horizontal_metre;
	for (const auto &road : roads) {
		if (!road.lit || road.rank < min_rank || road.count < 2 ||
				road.first > points.size() || road.count > points.size() - road.first)
			continue;
		if (road.max_x < origin_x || road.min_x >= origin_x + side ||
				road.max_z < origin_z || road.min_z >= origin_z + side)
			continue;
		const Point *line = points.data() + road.first;
		double until_next = spacing;
		for (std::uint32_t i = 1; i < road.count; ++i) {
			const auto &a = line[i - 1];
			const auto &b = line[i];
			const double dx = b.x - a.x;
			const double dz = b.z - a.z;
			const double length = std::hypot(dx, dz);
			while (until_next <= length) {
				const double t = until_next / length;
				add_lamp(std::llround(a.x + dx * t), std::llround(a.z + dz * t));
				until_next += spacing;
			}
			until_next -= length;
		}
	}

	for (const auto &footprint : footprints) {
		if (!(footprint.height > 0.0))
			continue;
		const auto x = (std::int64_t(footprint.min_x) + footprint.max_x) / 2;
		const auto z = (std::int64_t(footprint.min_z) + footprint.max_z) / 2;
		if (!inside(x, z) || lightHash(x, z) % thin != 0)
			continue;
		const double surface = ground(x, z);
		if (!std::isfinite(surface))
			continue;
		// The light floats just above the roof, where the building cells do not
		// hide it.
		lights.push_back(
				FarLight{x, std::llround(surface + footprint.height + vertical_metre), z,
						building_light_level, true});
	}
}

// Radius of the pool of light that a street lamp casts on the ground, in metres.
inline constexpr double lamp_pool_radius_metres = 12.0;
// Light level of a lamp pool right below the lamp.
inline constexpr std::uint8_t lamp_pool_level = street_light_level;

// Night light that the street lamps of the block cast on the cells around them.
// Every air cell of a pool carries a night light level, so the faces of the
// terrain, roads and walls beside it are lit after dark. Building lights are
// points above roofs and cast no pool. A metre is given in world nodes,
// separately for the horizontal and the vertical scale.
template <typename Ground>
inline void collectLightPools(const std::vector<FarLight> &lights, std::int64_t origin_x,
		std::int64_t origin_y, std::int64_t origin_z, std::int64_t cell,
		double horizontal_metre, double vertical_metre, bool surface_round_up,
		Ground &&ground, std::array<std::uint8_t, block_volume> &night_light)
{
	night_light.fill(0);
	// The pool in cells. A pool smaller than one cell only lights the cell of
	// the lamp, but keeps at least half of the lamp level so coarse steps do not
	// turn black right below the lamp.
	const double pool = lamp_pool_radius_metres * horizontal_metre / cell;
	const double reach = std::floor(pool);
	const double centre = lamp_pool_level * std::min(1.0, std::max(0.5, pool));
	const std::int64_t side = block_cells * cell;
	for (const auto &light : lights) {
		if (light.building)
			continue;
		if (light.x < origin_x || light.x >= origin_x + side || light.z < origin_z ||
				light.z >= origin_z + side)
			continue;
		const double surface = ground(light.x, light.z);
		if (!std::isfinite(surface))
			continue;
		const auto column = floorDiv(light.x - origin_x, cell);
		const auto row = floorDiv(light.z - origin_z, cell);
		// The terrain surface cell of the lamp's column. Air cells from there up
		// to the lamp carry the light.
		const auto surface_y = surfaceCell(surface, origin_y, cell, surface_round_up);
		const auto lamp_y = floorDiv(
				std::llround(surface + lamp_height_metres * vertical_metre) - origin_y,
				cell);
		for (auto dz = -reach; dz <= reach; ++dz) {
			for (auto dx = -reach; dx <= reach; ++dx) {
				const double distance =
						std::hypot(static_cast<double>(dx), static_cast<double>(dz));
				if (distance > pool)
					continue;
				const auto level = static_cast<std::uint8_t>(
						std::llround(centre * (1.0 - distance / pool)));
				if (level == 0)
					continue;
				const auto x = column + dx;
				const auto z = row + dz;
				if (x < 0 || x >= block_cells || z < 0 || z >= block_cells)
					continue;
				// One cell above the lamp is lit too, so walls beside the lamp
				// are lit.
				for (auto y = surface_y + 1; y <= lamp_y + 1; ++y) {
					if (y < 0 || y >= block_cells)
						continue;
					const auto index = cellIndex(static_cast<int>(x), static_cast<int>(y),
							static_cast<int>(z));
					night_light[index] = std::max(night_light[index], level);
				}
			}
		}
	}
}

// Keeps the lights with the smallest hashes when a block has too many of them.
inline void limitLights(std::vector<FarLight> &lights)
{
	if (lights.size() <= lights_per_block)
		return;
	std::nth_element(lights.begin(), lights.begin() + lights_per_block, lights.end(),
			[](const FarLight &a, const FarLight &b) {
				return lightHash(a.x, a.z) < lightHash(b.x, b.z);
			});
	lights.resize(lights_per_block);
}

// Fills terrain and then extrudes the footprints of one point list.
template <typename Ground>
inline bool voxelizeBlock(const std::vector<Footprint> &footprints,
		const std::vector<Point> &points, std::int64_t origin_x, std::int64_t origin_y,
		std::int64_t origin_z, std::int64_t cell, double min_cells, Ground &&ground,
		std::array<Cell, block_volume> &cells)
{
	fillTerrain(origin_x, origin_y, origin_z, cell, ground, cells);
	return voxelizeFootprints(footprints, points, origin_x, origin_y, origin_z, cell,
			min_cells, ground, cells);
}
} // namespace earth_far_osm
