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

#include "fm_earth_far_osm_build.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <osmium/builder/attr.hpp>
#include <osmium/handler.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/sparse_file_array.hpp>
#include <osmium/io/file.hpp>
#include <osmium/io/reader.hpp>
#include <osmium/io/writer.hpp>
#include <osmium/osm/box.hpp>
#include <osmium/osm/entity_bits.hpp>
#include <osmium/osm/node.hpp>
#include <osmium/osm/relation.hpp>
#include <osmium/osm/way.hpp>
#include <osmium/visitor.hpp>

#include "fm_earth_far_osm_cache.h"

namespace earth_far_osm
{
namespace
{
using Points = std::vector<Point>;

std::string_view trim(std::string_view text)
{
	const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)); };
	while (!text.empty() && space(text.front()))
		text.remove_prefix(1);
	while (!text.empty() && space(text.back()))
		text.remove_suffix(1);
	return text;
}

// Inner rings and building parts of a relation are small details at far distances.
bool isInnerRole(const char *role)
{
	std::string text{role ? role : ""};
	std::transform(text.begin(), text.end(), text.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	const auto value = trim(text);
	return value == "inner" || value == "part";
}

template <typename TagList>
HeightTags readTags(const TagList &tags)
{
	HeightTags result;
	for (const auto &tag : tags) {
		const std::string_view key{tag.key()};
		const std::string_view value{tag.value()};
		if (key == "type")
			result.type = value;
		else if (key == "building")
			result.building = value;
		else if (key == "building:part")
			result.part = value;
		else if (key == "man_made")
			result.man_made = value;
		else if (key == "location")
			result.location = value;
		else if (key == "height")
			result.height = value;
		else if (key == "building:height")
			result.building_height = value;
		else if (key == "building:levels" || (key == "levels" && result.levels.empty()))
			result.levels = value;
		else if (key == "roof:levels")
			result.roof_levels = value;
		else if (key == "roof:height")
			result.roof_height = value;
		else if (key == "roof:shape")
			result.roof_shape = value;
		else if (key == "highway")
			result.highway = value;
		else if (key == "tunnel")
			result.tunnel = value;
		else if (key == "lit")
			result.lit = value;
		else if (key == "area")
			result.area = value;
		else if (key == "aeroway")
			result.aeroway = value;
		else if (key == "natural")
			result.natural = value;
		else if (key == "waterway")
			result.waterway = value;
		else if (key == "landuse")
			result.landuse = value;
		else if (key == "leisure")
			result.leisure = value;
		else if (key == "width")
			result.width = value;
		else if (key == "crossing")
			result.crossing = value;
		else if (key == "crossing:signals")
			result.crossing_signals = value;
		else if (key == "surface")
			result.surface = value;
	}
	return result;
}

// A derived level removes line and ring detail smaller than this share of its
// cell size.
inline constexpr double cache_simplify_fraction = 0.5;

std::int64_t milli(double value)
{
	if (!std::isfinite(value))
		return 0;
	const double scaled = std::llround(value * 1000.0);
	return static_cast<std::int64_t>(std::clamp(scaled, -9.0e15, 9.0e15));
}

// Writes the base far OSM cache level of one grid tile as a standard OSM PBF
// file. Every area and line is written as an OSM way that carries its node
// locations (the PBF LocationsOnWays feature). Street lamps and traffic signals
// are written as tagged OSM nodes. The fm:bucket tag stores the highest step at which a feature
// is still drawn; coarser cache levels are derived from this file by filtering
// that tag.
class PbfSink
{
public:
	PbfSink(const std::string &path, const Projection &projection, const CacheInfo &info,
			double tile_lat0, double tile_lon0) : m_projection(projection), m_path(path)
	{
		osmium::io::Header header;
		header.set("generator", cacheGenerator(info));
		header.add_box(osmium::Box{osmium::Location{tile_lon0, tile_lat0},
				osmium::Location{tile_lon0 + 1.0, tile_lat0 + 1.0}});
		m_writer = std::make_unique<osmium::io::Writer>(
				osmium::io::File{path, "pbf,locations_on_ways=true"}, header,
				osmium::io::overwrite::allow);
		m_writer->set_buffer_size(1 << 17);
	}

	void emit(std::uint8_t bucket, const CacheRecord &record, const Point *points,
			std::uint32_t count)
	{
		if (!(count > 0))
			return;

		const auto kind = static_cast<Feature>(record.kind);
		std::string tags;
		tags.reserve(160);
		tags += cache_tag_kind;
		tags += '=';
		tags += featureName(kind);
		tags += ',';
		tags += cache_tag_bucket;
		tags += '=';
		tags += std::to_string(bucket);
		if (kind == Feature::Building || kind == Feature::WaterArea ||
				kind == Feature::PavedArea ||
				(kind >= Feature::LandUrban && kind <= Feature::LandSnow)) {
			tags += ',';
			tags += cache_tag_area;
			tags += '=';
			tags += std::to_string(milli(record.area));
		}
		if (kind == Feature::Building) {
			tags += ',';
			tags += cache_tag_height;
			tags += '=';
			tags += std::to_string(milli(record.height));
			if (record.flags & cache_flag_always_visible) {
				tags += ',';
				tags += cache_tag_visible;
				tags += "=1";
			}
		}
		if (kind == Feature::Road || kind == Feature::Strip ||
				kind == Feature::WaterLine) {
			tags += ',';
			tags += cache_tag_rank;
			tags += '=';
			tags += std::to_string(record.rank);
			tags += ',';
			tags += cache_tag_half_width;
			tags += '=';
			tags += std::to_string(milli(record.half_width));
			if (record.flags & cache_flag_lit) {
				tags += ',';
				tags += cache_tag_lit;
				tags += "=1";
			}
		}

		osmium::memory::Buffer buffer{4096, osmium::memory::Buffer::auto_grow::yes};
		// A street lamp or traffic signal is a node of its own. An OSM way with a
		// single node would not be valid input for the usual OSM tools.
		if (kind == Feature::Lamp) {
			const auto id = m_next_node++;
			osmium::builder::add_node(buffer, osmium::builder::attr::_id(id),
					osmium::builder::attr::_version(1),
					osmium::builder::attr::_location(
							longitudeOf(m_projection, points[0].x),
							latitudeOf(m_projection, points[0].z)),
					osmium::builder::attr::_t(tags.c_str()));
		} else {
			std::vector<osmium::NodeRef> refs;
			refs.reserve(count);
			for (std::uint32_t i = 0; i < count; ++i) {
				refs.emplace_back(m_next_node++,
						osmium::Location{longitudeOf(m_projection, points[i].x),
								latitudeOf(m_projection, points[i].z)});
			}
			osmium::builder::add_way(buffer, osmium::builder::attr::_id(m_next_way++),
					osmium::builder::attr::_version(1),
					osmium::builder::attr::_t(tags.c_str()),
					osmium::builder::attr::_nodes(refs));
		}

		for (const auto &item : buffer)
			(*m_writer)(item);

		m_features += 1;
		m_points += count;
	}

	void close() { m_writer->close(); }

	std::uint64_t features() const { return m_features; }
	std::uint64_t points() const { return m_points; }

	std::uint64_t bytes() const
	{
		std::error_code error;
		const auto size = std::filesystem::file_size(m_path, error);
		return error ? 0 : size;
	}

private:
	Projection m_projection;
	std::filesystem::path m_path;
	std::unique_ptr<osmium::io::Writer> m_writer;
	osmium::object_id_type m_next_node{1};
	osmium::object_id_type m_next_way{1};
	std::uint64_t m_features{};
	std::uint64_t m_points{};
};

// First pass: remembers the ways that are outer members of the multipolygon
// relations the far mesh draws, so the main pass only has to keep those.
class MemberCollector : public osmium::handler::Handler
{
public:
	explicit MemberCollector(std::unordered_set<std::int64_t> &members) :
			m_members(members)
	{
	}

	void relation(const osmium::Relation &relation)
	{
		const auto tags = readTags(relation.tags());
		if (!isBuilding(tags) && !isTower(tags) && !isWaterArea(tags) && !landCover(tags))
			return;
		const auto type = tags.type;
		if (!type.empty() && type != "multipolygon" && type != "building")
			return;
		for (const auto &member : relation.members()) {
			if (member.type() != osmium::item_type::way || isInnerRole(member.role()))
				continue;
			m_members.insert(static_cast<std::int64_t>(member.ref()));
		}
	}

private:
	std::unordered_set<std::int64_t> &m_members;
};

// Main pass: turns every feature of the tile into a cached PBF way.
class BuildHandler : public osmium::handler::Handler
{
public:
	BuildHandler(const Projection &projection, const CacheInfo &info, PbfSink &sink,
			const std::unordered_set<std::int64_t> &members) :
			m_projection(projection), m_info(info), m_max_step(info.max_step),
			m_min_cells(info.min_cells), m_sink(sink), m_members(members),
			m_height_scale(heightScale(projection))
	{
		const double scale = std::abs(projection.scale_x);
		m_horizontal_metre = scale > 0.0 ? 1.0 / scale : 1.0;
	}

	void node(const osmium::Node &node)
	{
		if (!node.location() || node.tags().empty())
			return;
		const auto tags = readTags(node.tags());
		const auto x = degreeToNode(node.location().lon() - m_projection.center_x,
				m_projection.scale_x, m_projection.metres_per_degree);
		const auto z = degreeToNode(node.location().lat() - m_projection.center_z,
				m_projection.scale_z, m_projection.metres_per_degree);
		if (tags.highway == "street_lamp" || isTrafficSignal(tags)) {
			emitLamp(x, z);
			return;
		}
		const bool tower = isTower(tags);
		if (!isBuilding(tags) && !tower)
			return;
		// Tagged nodes have no outline, so a small square stands in for them.
		const std::int32_t half = tower ? 2 : 3;
		const Points square{{1, x - half, z - half}, {2, x + half, z - half},
				{3, x + half, z + half}, {4, x - half, z + half}};
		emitRing(square, Feature::Building, heightMeters(tags), tower);
	}

	void way(const osmium::Way &way)
	{
		const auto way_id = static_cast<std::int64_t>(way.id());
		const bool member = m_members.count(way_id) != 0;
		if (!member && way.tags().empty())
			return;
		Points points;
		points.reserve(way.nodes().size());
		for (const auto &ref : way.nodes()) {
			if (!ref.location())
				continue;
			points.push_back(Point{static_cast<std::int64_t>(ref.ref()),
					degreeToNode(ref.location().lon() - m_projection.center_x,
							m_projection.scale_x, m_projection.metres_per_degree),
					degreeToNode(ref.location().lat() - m_projection.center_z,
							m_projection.scale_z, m_projection.metres_per_degree)});
		}
		if (points.size() < 2)
			return;
		if (member)
			m_member_points.emplace(way_id, points);

		if (way.tags().empty())
			return;
		const auto tags = readTags(way.tags());
		const bool closed = closedRing(points.data(), points.size());
		const bool tower = isTower(tags);
		if (isBuilding(tags) || tower)
			emitRing(points, Feature::Building, heightMeters(tags), tower);
		if (const auto rank = drawableRoadRank(tags); rank)
			emitLine(points, Feature::Road, *rank, 0.0f, isLitRoad(tags));
		// Airport runways and taxiways are wide paved strips.
		if (const auto width = airportStripWidth(tags); width)
			emitLine(points, Feature::Strip, 5,
					static_cast<float>(*width * 0.5 * m_horizontal_metre), false);
		// Rivers, streams and canals that are not mapped as an area.
		if (const auto waterway = waterwayLine(tags); waterway && !closed)
			emitLine(points, Feature::WaterLine, waterway->first,
					static_cast<float>(waterway->second * 0.5 * m_horizontal_metre),
					false);
		// Water areas, airport aprons and land cover.
		if (closed) {
			if (isWaterArea(tags)) {
				emitRing(points, Feature::WaterArea, 0.0, false);
			} else if (isPavedArea(tags)) {
				emitRing(points, Feature::PavedArea, 0.0, false);
			} else if (const auto kind = landCover(tags)) {
				emitRing(points, landFeature(*kind), 0.0, false);
			}
		}
	}

	void relation(const osmium::Relation &relation)
	{
		const auto tags = readTags(relation.tags());
		const bool tower = isTower(tags);
		const bool building = isBuilding(tags);
		const bool water = isWaterArea(tags);
		const auto land = landCover(tags);
		if (!building && !tower && !water && !land)
			return;
		const auto type = tags.type;
		if (!type.empty() && type != "multipolygon" && type != "building")
			return;
		std::vector<Points> pieces;
		for (const auto &member : relation.members()) {
			if (member.type() != osmium::item_type::way || isInnerRole(member.role()))
				continue;
			const auto found =
					m_member_points.find(static_cast<std::int64_t>(member.ref()));
			if (found != m_member_points.end())
				pieces.push_back(found->second);
		}
		for (const auto &ring : assembleRings(std::move(pieces))) {
			if (building || tower)
				emitRing(ring, Feature::Building, heightMeters(tags), tower);
			if (water)
				emitRing(ring, Feature::WaterArea, 0.0, false);
			if (land)
				emitRing(ring, landFeature(*land), 0.0, false);
		}
	}

private:
	void fillBounds(CacheRecord &record, const Point *points, std::uint32_t count) const
	{
		record.min_x = record.max_x = points[0].x;
		record.min_z = record.max_z = points[0].z;
		for (std::uint32_t i = 1; i < count; ++i) {
			record.min_x = std::min(record.min_x, points[i].x);
			record.max_x = std::max(record.max_x, points[i].x);
			record.min_z = std::min(record.min_z, points[i].z);
			record.max_z = std::max(record.max_z, points[i].z);
		}
	}

	std::uint8_t limitFor(Feature kind) const { return cacheLimitFor(m_info, kind); }

	void emitRing(const Points &ring, Feature kind, double height_metres, bool tower)
	{
		std::uint32_t count = static_cast<std::uint32_t>(ring.size());
		if (count < 3)
			return;
		// Leave out a repeated closing node.
		if (closedRing(ring.data(), ring.size()))
			--count;
		if (count < 3)
			return;
		const double height = height_metres / m_height_scale;
		if (kind == Feature::Building && (!std::isfinite(height) || !(height > 0.0)))
			return;

		CacheRecord record;
		fillBounds(record, ring.data(), count);
		record.area = ringArea(ring.data(), count);
		record.height = static_cast<float>(height);
		record.kind = static_cast<std::uint8_t>(kind);
		record.flags = tower ? cache_flag_always_visible : 0;
		const std::uint8_t bucket =
				tower ? m_max_step
					  : (kind == Feature::Building
										? cacheBucketForBuilding(record.area,
												  (record.min_x + record.max_x) / 2,
												  (record.min_z + record.max_z) / 2,
												  m_min_cells, m_max_step)
										: cacheBucketForArea(
												  record.area, m_min_cells, m_max_step));
		const auto limit = limitFor(kind);
		if (bucket == 0 || limit == 0)
			return;
		m_sink.emit(std::min(bucket, limit), record, ring.data(), count);
	}

	void emitLine(const Points &line, Feature kind, std::uint8_t rank, float half_width,
			bool lit)
	{
		if (line.size() < 2)
			return;
		CacheRecord record;
		const auto count = static_cast<std::uint32_t>(line.size());
		fillBounds(record, line.data(), count);
		record.half_width = half_width;
		record.kind = static_cast<std::uint8_t>(kind);
		record.flags = lit ? cache_flag_lit : 0;
		record.rank = rank;
		const std::uint8_t bucket = kind == Feature::Strip
											? m_max_step
											: cacheBucketForRank(rank, m_max_step);
		const auto limit = limitFor(kind);
		if (bucket == 0 || limit == 0)
			return;
		m_sink.emit(std::min(bucket, limit), record, line.data(), count);
	}

	void emitLamp(std::int32_t x, std::int32_t z)
	{
		const std::uint8_t bucket = cacheBucketForLamp(x, z, m_max_step);
		if (bucket == 0 || m_info.lights == 0)
			return;
		CacheRecord record;
		record.min_x = record.max_x = x;
		record.min_z = record.max_z = z;
		record.kind = static_cast<std::uint8_t>(Feature::Lamp);
		const Point point{0, x, z};
		m_sink.emit(std::min(bucket, m_info.lights), record, &point, 1);
	}

	const Projection &m_projection;
	CacheInfo m_info;
	std::uint8_t m_max_step;
	double m_min_cells;
	PbfSink &m_sink;
	const std::unordered_set<std::int64_t> &m_members;
	double m_height_scale;
	double m_horizontal_metre{1.0};
	std::unordered_map<std::int64_t, Points> m_member_points;
};

std::string_view tagValue(const osmium::TagList &tags, const char *key)
{
	const char *value = tags.get_value_by_key(key);
	return value ? std::string_view{value} : std::string_view{};
}

std::int64_t parseIntTag(const osmium::TagList &tags, const char *key)
{
	const auto text = tagValue(tags, key);
	std::int64_t value = 0;
	if (text.empty())
		return 0;
	const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
	return result.ec == std::errc{} ? value : 0;
}

// Copies the features of a finer cumulative level into a coarser one. A feature
// is kept when its highest visible step (fm:bucket) is at least the new level.
// Ways carry their node locations (PBF LocationsOnWays), so a kept way is copied
// without any node lookup or extra geometry objects.
class DeriveHandler : public osmium::handler::Handler
{
public:
	DeriveHandler(osmium::io::Writer &writer, std::uint8_t level,
			const Projection &projection, double tolerance) :
			m_writer(writer), m_level(level), m_projection(projection),
			m_tolerance(tolerance)
	{
	}

	void node(const osmium::Node &node)
	{
		if (!node.location() ||
				tagValue(node.tags(), cache_tag_kind) != featureName(Feature::Lamp) ||
				parseIntTag(node.tags(), cache_tag_bucket) < m_level)
			return;
		osmium::memory::Buffer buffer{1024, osmium::memory::Buffer::auto_grow::yes};
		osmium::builder::add_node(buffer, osmium::builder::attr::_id(node.id()),
				osmium::builder::attr::_version(1),
				osmium::builder::attr::_location(node.location()),
				osmium::builder::attr::_tags(node.tags()));
		write(buffer);
		m_features += 1;
		m_points += 1;
	}

	void way(const osmium::Way &way)
	{
		if (parseIntTag(way.tags(), cache_tag_bucket) < m_level)
			return;

		const auto kind = featureFromName(tagValue(way.tags(), cache_tag_kind));
		const bool ring = kind && isAreaFeature(*kind);
		std::vector<osmium::NodeRef> refs;
		std::vector<PlanarPoint> planar;
		refs.reserve(way.nodes().size());
		planar.reserve(way.nodes().size());
		bool valid = true;
		for (const auto &ref : way.nodes()) {
			if (!ref.location()) {
				valid = false;
				break;
			}
			refs.push_back(ref);
			const double scale_x =
					std::abs(m_projection.scale_x) > 0.0 ? m_projection.scale_x : 1.0;
			const double scale_z =
					std::abs(m_projection.scale_z) > 0.0 ? m_projection.scale_z : 1.0;
			planar.push_back(PlanarPoint{(ref.location().lon() - m_projection.center_x) *
												 m_projection.metres_per_degree / scale_x,
					(ref.location().lat() - m_projection.center_z) *
							m_projection.metres_per_degree / scale_z});
		}

		// At a coarse step a line or outline should not keep detail far below the
		// cell size. The finer cache level is used as the source, so simplification
		// happens progressively as the levels get coarser.
		std::vector<osmium::NodeRef> simplified;
		std::size_t points = way.nodes().size();
		if (valid && refs.size() > 2) {
			const auto indices =
					simplifyPolylineIndices(planar, m_tolerance, ring, ring ? 3 : 2);
			simplified.reserve(indices.size());
			for (const auto index : indices)
				simplified.push_back(refs[index]);
			points = simplified.size();
		}
		osmium::memory::Buffer buffer{4096, osmium::memory::Buffer::auto_grow::yes};
		if (simplified.empty()) {
			osmium::builder::add_way(buffer, osmium::builder::attr::_id(way.id()),
					osmium::builder::attr::_version(1),
					osmium::builder::attr::_tags(way.tags()),
					osmium::builder::attr::_nodes(way.nodes()));
		} else {
			osmium::builder::add_way(buffer, osmium::builder::attr::_id(way.id()),
					osmium::builder::attr::_version(1),
					osmium::builder::attr::_tags(way.tags()),
					osmium::builder::attr::_nodes(simplified));
		}
		write(buffer);
		m_features += 1;
		m_points += points;
	}

	std::uint64_t features() const { return m_features; }
	std::uint64_t points() const { return m_points; }

private:
	void write(osmium::memory::Buffer &buffer)
	{
		for (const auto &item : buffer)
			m_writer(item);
	}

	osmium::io::Writer &m_writer;
	std::uint8_t m_level;
	const Projection &m_projection;
	double m_tolerance;
	std::uint64_t m_features{};
	std::uint64_t m_points{};
};

// Reads the cache PBF back into a tile. Each way carries its node locations.
class CacheReadHandler : public osmium::handler::Handler
{
public:
	CacheReadHandler(const Projection &projection, Tile &tile) :
			m_projection(projection), m_tile(tile)
	{
	}

	void node(const osmium::Node &node)
	{
		const auto &location = node.location();
		if (!location)
			return;
		// Street lamps and traffic signals are stored as tagged nodes, every other
		// cache object is a way with its own node locations.
		if (const auto kind = featureFromName(tagValue(node.tags(), cache_tag_kind));
				kind && *kind == Feature::Lamp) {
			const auto x = degreeToNode(location.lon() - m_projection.center_x,
					m_projection.scale_x, m_projection.metres_per_degree);
			const auto z = degreeToNode(location.lat() - m_projection.center_z,
					m_projection.scale_z, m_projection.metres_per_degree);
			m_tile.lamps.push_back(Lamp{x, z});
			const bool empty = m_tile.max_x < m_tile.min_x;
			m_tile.min_x = empty ? x : std::min(m_tile.min_x, x);
			m_tile.min_z = empty ? z : std::min(m_tile.min_z, z);
			m_tile.max_x = empty ? x : std::max(m_tile.max_x, x);
			m_tile.max_z = empty ? z : std::max(m_tile.max_z, z);
		}
	}

	void way(const osmium::Way &way)
	{
		const auto kind = featureFromName(tagValue(way.tags(), cache_tag_kind));
		if (!kind)
			return;
		const auto &nodes = way.nodes();
		if (nodes.empty())
			return;

		const auto first = static_cast<std::uint32_t>(m_tile.points.size());
		std::uint32_t count = 0;
		for (const auto &ref : nodes) {
			if (!ref.location())
				continue;
			m_tile.points.push_back(Point{static_cast<std::int64_t>(ref.ref()),
					degreeToNode(ref.location().lon() - m_projection.center_x,
							m_projection.scale_x, m_projection.metres_per_degree),
					degreeToNode(ref.location().lat() - m_projection.center_z,
							m_projection.scale_z, m_projection.metres_per_degree)});
			++count;
		}
		if (count < 1)
			return;

		Footprint outline;
		outline.first = first;
		outline.count = count;
		outline.min_x = outline.max_x = m_tile.points[first].x;
		outline.min_z = outline.max_z = m_tile.points[first].z;
		for (std::uint32_t i = 1; i < count; ++i) {
			const auto &point = m_tile.points[first + i];
			outline.min_x = std::min(outline.min_x, point.x);
			outline.max_x = std::max(outline.max_x, point.x);
			outline.min_z = std::min(outline.min_z, point.z);
			outline.max_z = std::max(outline.max_z, point.z);
		}
		outline.area =
				static_cast<double>(parseIntTag(way.tags(), cache_tag_area)) / 1000.0;
		outline.height =
				static_cast<double>(parseIntTag(way.tags(), cache_tag_height)) / 1000.0;
		outline.always_visible = parseIntTag(way.tags(), cache_tag_visible) != 0;

		Road line;
		line.first = first;
		line.count = count;
		line.min_x = outline.min_x;
		line.max_x = outline.max_x;
		line.min_z = outline.min_z;
		line.max_z = outline.max_z;
		line.rank = static_cast<std::uint8_t>(std::clamp<std::int64_t>(
				parseIntTag(way.tags(), cache_tag_rank), 0, 255));
		line.half_width = static_cast<float>(
				static_cast<double>(parseIntTag(way.tags(), cache_tag_half_width)) /
				1000.0);
		line.lit = parseIntTag(way.tags(), cache_tag_lit) != 0;

		LandArea land;
		land.ring = outline;

		switch (*kind) {
		case Feature::Building:
			m_tile.footprints.push_back(outline);
			break;
		case Feature::WaterArea:
			m_tile.water_areas.push_back(outline);
			break;
		case Feature::PavedArea:
			m_tile.paved_areas.push_back(outline);
			break;
		case Feature::LandUrban:
		case Feature::LandBare:
		case Feature::LandGrass:
		case Feature::LandField:
		case Feature::LandForest:
		case Feature::LandSand:
		case Feature::LandRock:
		case Feature::LandIce:
		case Feature::LandSnow:
			land.kind = landCell(*kind);
			m_tile.land_areas.push_back(land);
			break;
		case Feature::Road:
			line.kind = Line::Road;
			m_tile.roads.push_back(line);
			break;
		case Feature::Strip:
			line.kind = Line::Strip;
			m_tile.roads.push_back(line);
			break;
		case Feature::WaterLine:
			line.kind = Line::Water;
			m_tile.roads.push_back(line);
			break;
		case Feature::Lamp:
			break;
		}

		const bool empty = m_tile.max_x < m_tile.min_x;
		m_tile.min_x = empty ? outline.min_x : std::min(m_tile.min_x, outline.min_x);
		m_tile.min_z = empty ? outline.min_z : std::min(m_tile.min_z, outline.min_z);
		m_tile.max_x = empty ? outline.max_x : std::max(m_tile.max_x, outline.max_x);
		m_tile.max_z = empty ? outline.max_z : std::max(m_tile.max_z, outline.max_z);
	}

private:
	const Projection &m_projection;
	Tile &m_tile;
};
} // namespace

bool buildFarOsmCache(const std::string &pbf_path, const Projection &projection,
		double tile_lat0, double tile_lon0, const CacheInfo &info,
		const std::string &output_dir, CacheStats *stats, std::string *error)
{
	const auto start = std::chrono::steady_clock::now();
	CacheStats local_stats;
	if (!stats)
		stats = &local_stats;
	*stats = {};

	std::error_code create_error;
	std::filesystem::create_directories(output_dir, create_error);
	if (create_error) {
		if (error)
			*error = "can not create " + output_dir + ": " + create_error.message();
		return false;
	}

	try {
		const osmium::io::File source{pbf_path, "pbf"};

		// The ways of multipolygon relations are untagged, so the relations are read
		// first to know which ways the main pass has to keep.
		std::unordered_set<std::int64_t> members;
		{
			MemberCollector collector{members};
			osmium::io::Reader reader{source, osmium::osm_entity_bits::relation};
			osmium::apply(reader, collector);
			reader.close();
		}

		const auto base = std::filesystem::path(output_dir) / cacheStepFileName(1);
		PbfSink sink{base.string(), projection, info, tile_lat0, tile_lon0};
		BuildHandler handler{projection, info, sink, members};

		// Node locations of a whole grid tile do not fit into memory, so they are
		// kept in a temporary file.
		using index_type =
				osmium::index::map::SparseFileArray<osmium::unsigned_object_id_type,
						osmium::Location>;
		using cache_type = osmium::handler::NodeLocationsForWays<index_type>;
		index_type index;
		cache_type node_cache{index};
		node_cache.ignore_errors();
		osmium::io::Reader reader{source};
		osmium::apply(reader, node_cache, handler);
		reader.close();

		sink.close();
		stats->features = sink.features();
		stats->points = sink.points();
		stats->bytes = sink.bytes();
		stats->seconds =
				std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
						.count();
		return true;
	} catch (const std::exception &exception) {
		if (error)
			*error = exception.what();
		return false;
	}
}

std::optional<CacheInfo> readCacheInfo(const std::string &path)
{
	try {
		osmium::io::Reader reader{osmium::io::File{path, "pbf"}};
		const auto header = reader.header();
		reader.close();
		return cacheParseGenerator(header.get("generator"));
	} catch (const std::exception &) {
		return std::nullopt;
	}
}

bool readFarOsmCache(const std::string &path, const Projection &projection, Tile &tile)
{
	if (!readCacheInfo(path))
		return false;
	try {
		tile = Tile{};
		CacheReadHandler handler{projection, tile};
		osmium::io::Reader reader{osmium::io::File{path, "pbf"}};
		osmium::apply(reader, handler);
		reader.close();
		return true;
	} catch (const std::exception &) {
		return false;
	}
}
bool deriveFarOsmCacheLevel(const std::string &output_dir, std::uint8_t level,
		const Projection &projection, CacheStats *stats, std::string *error)
{
	const auto start = std::chrono::steady_clock::now();
	CacheStats local_stats;
	if (!stats)
		stats = &local_stats;
	*stats = {};
	if (level < 2 || level > cache_step_max) {
		if (error)
			*error = "cache level out of range";
		return false;
	}

	const std::filesystem::path dir{output_dir};
	const auto input = dir / cacheStepFileName(static_cast<std::uint8_t>(level - 1));
	const auto output = dir / cacheStepFileName(level);
	const auto temporary = dir / (cacheStepFileName(level) + ".tmp");
	if (!std::filesystem::exists(input)) {
		if (error)
			*error = "missing cache level " + input.filename().string();
		return false;
	}

	std::error_code error_code;
	std::filesystem::remove(temporary, error_code);

	try {
		osmium::io::Reader reader{osmium::io::File{input.string(), "pbf"}};
		const auto header = reader.header();
		osmium::io::Writer writer{
				osmium::io::File{temporary.string(), "pbf,locations_on_ways=true"},
				header, osmium::io::overwrite::allow};
		writer.set_buffer_size(1 << 17);
		const auto cell = std::int64_t{1} << level;
		DeriveHandler handler{writer, level, projection, cell * cache_simplify_fraction};
		osmium::apply(reader, handler);
		reader.close();
		writer.close();

		std::filesystem::remove(output, error_code);
		std::filesystem::rename(temporary, output, error_code);
		if (error_code) {
			if (error)
				*error = "can not move " + temporary.string() + " to " + output.string() +
						 ": " + error_code.message();
			return false;
		}
		stats->features = handler.features();
		stats->points = handler.points();
		std::error_code size_error;
		stats->bytes = std::filesystem::file_size(output, size_error);
		if (size_error)
			stats->bytes = 0;
		stats->seconds =
				std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
						.count();
		return true;
	} catch (const std::exception &exception) {
		std::filesystem::remove(temporary, error_code);
		if (error)
			*error = exception.what();
		return false;
	}
}
} // namespace earth_far_osm
