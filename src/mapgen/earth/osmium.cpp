#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "log.h"
#include "mapgen/earth/arnis-cpp/src/element_processing/relation_area.h"
#include "mapgen/earth/osmium-inl.h"
#include "mapgen/earth/arnis-cpp/src/args.h"
#include "mapgen/earth/fm_osm_relation_tags.h"
#include "mapgen/earth/http.h"
#include "settings.h"
#if USE_OSMIUM_TOOL
#include "mapgen/earth/osmium-tool/src/command_extract.hpp"
#endif
#if !defined(FILE_INCLUDED)
#include <osmium/area/assembler.hpp>
#include <osmium/area/multipolygon_manager.hpp>
#include <osmium/dynamic_handler.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/sparse_mem_array.hpp>
#include <osmium/io/file.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/io/reader.hpp>
#include <osmium/osm/entity_bits.hpp>
#include <osmium/osm/node.hpp>
#include <osmium/osm/relation.hpp>
#include <osmium/osm/way.hpp>
#include <osmium/tags/tags_filter.hpp>

#include "mapgen/mapgen_earth.h"
#endif

#include "arnis-cpp/src/data_processing.h"
#include "arnis-cpp/src/building_suppression.h"
#include "arnis-cpp/src/net.h"
// fm: Share complete bridge geometry between streamed chunks.
#include "arnis-cpp/src/element_processing/fm_bridge_context.h"
// ===
// fm: Keep C++ preprocessing aligned with the Rust highway pavement filter.
#include "arnis-cpp/src/element_processing/highways.h"
// ===
// Native track geometry is planned before chunk-local feature clipping.
#include "arnis-cpp/src/element_processing/advtrains.h"
#include "arnis-cpp/src/fm_native_trains.h"
#include "map.h"
#include "arnis-cpp/src/clipping.h"
#include "arnis-cpp/src/floodfill_cache.h"
#include "arnis-cpp/src/osm_parser.h"
#include "arnis-cpp/src/overture.h"
#include "arnis-cpp/src/element_processing/way_segments.h"
#include "arnis-cpp/src/element_processing/road_detail.h"
#include "arnis-cpp/src/element_processing/parking_lots.h"
#include "arnis-cpp/src/element_processing/field_texture.h"
#include "arnis-cpp/src/element_processing/camp_sites.h"
#include "arnis-cpp/src/element_processing/cemetery.h"
#include "arnis-cpp/src/element_processing/fortifications.h"
#include "arnis-cpp/src/map_transformation/align.h"
#include "arnis-cpp/src/map_transformation/rotate/rotator.h"
#include "arnis-cpp/src/projection/projection_spec.h"
#include "arnis-cpp/src/water_detail.h"
#include "arnis-cpp/src/models_3d/wikidata/prescan.h"
#include "arnis-cpp/src/models_3d/three_dmr/prescan.h"
#include "arnis-cpp/src/unicode_text.h"

#if 0
static constexpr auto floor_height = 4;
static constexpr auto default_floors = 2;

class MyHandlerManual : public osmium::handler::Handler
{
	MapgenEarth *mg;
	const bool todo{false};

public:
	MyHandlerManual(MapgenEarth *mg) : mg{mg} {}

	void osm_object(const osmium::OSMObject &osm_object) const noexcept {}

	bool pos_ok(const v2pos_t &pos)
	{
		return (pos.X >= mg->node_min.X && pos.X < mg->node_max.X &&
				pos.Y >= mg->node_min.Z && pos.Y < mg->node_max.Z);
	};

	void build_poly(const osmium::NodeRefList &a, pos_t h_min, pos_t h, MapNode n,
			bool use_surface_height = false)
	{

		v2pos_t prev_pos;
		size_t prev_ok{};
		pos_t y{};
		size_t num{};
		for (const auto &node_ref : a) {
			if (!node_ref.location())
				continue;

			{
				v2pos_t pos = mg->ll_to_pos(
						ll(node_ref.location().lat(), node_ref.location().lon()));

				if (!num++) {
					y = mg->get_height(pos.X, pos.Y);
				}
				if (prev_ok && (pos_ok(pos) || pos_ok(prev_pos))) {
					mg->bresenham(pos.X, pos.Y, prev_pos.X, prev_pos.Y,
							y + h_min, h - h_min, n);
				}
				prev_pos = pos;
				++prev_ok;
			}
		}

		for (const auto &h_use :
				{static_cast<pos_t>(h_min), static_cast<pos_t>(h)}) { //try roof

			auto at_y = h_use + y;

			if (at_y < mg->node_min.Y || at_y > mg->node_max.Y) {
				continue;
			}

			std::vector<v2pos_t> list;
			for (const auto &node_ref : a) {
				v2pos_t pos = mg->ll_to_pos(
						ll(node_ref.location().lat(), node_ref.location().lon()));
				list.emplace_back(pos);
			}
			auto area = flood_fill_area(list);
			for (const auto &pos2 : area) {
				if (use_surface_height) {
					y = mg->get_height(pos2.X, pos2.Y);
				}

				const v3pos_t pos = {pos2.X, static_cast<short>(h_use + y), pos2.Y};

				if (mg->vm->exists(pos)) {
					mg->vm->setNode(pos, n);
				}
			}
		}
	}

	void way(const osmium::Way &way)
	{

		if (!(way.tags().has_key("building") || way.tags().has_key("building:part"))) {
			return;
		}
		go_way(mg, way);
		return;

		MapNode n;
		pos_t h = 0;
		pos_t h_min = 0;
		bool use_surface_height = false;

		if (way.tags().has_key("height")) {
			h = stoi(way.tags().get_value_by_key("height"));
		}
		if (way.tags().has_key("min_height")) {
			h_min = stoi(way.tags().get_value_by_key("min_height"));
		}

		if (way.tags().has_key("building") || way.tags().has_key("building:part")) {
			if (!h) {
				if (const auto levels = way.tags().get_value_by_key("building:levels")) {
					h = floor_height * stoi(levels);
				} else {
					h = floor_height * default_floors;
				}
			}
			n = mg->c_cobble;
		} else if (way.tags().has_key("highway") || way.tags().has_key("aeroway")) {
			if (!h)
				h = 1;
			n = mg->c_cobble;
			use_surface_height = true;
		} else if (way.tags().has_key("barrier")) {
			if (!h)
				h = 2;
			n = mg->c_cobble;
			use_surface_height = true;
		} else if (way.tags().has_key("natural") &&
				   way.tags().get_value_by_key("natural") == std::string{"coastline"}) {
			if (!h)
				h = 1;
			n = mg->visible_surface_hot;
			use_surface_height = true;
		} else if (way.tags().has_key("waterway")) {
			if (!h)
				h = 1;
			n = mg->n_water;
			use_surface_height = true;
		} else {
			if (todo)
				DUMP("skip", way.id(), way.tags());
			return;
		}
		if (n) {
			build_poly(way.nodes(), h_min, h, n, use_surface_height);
		}
	}

	void relation(const osmium::Relation &relation)
	{

/*		if (!(relation.tags().has_key("building") ||
					relation.tags().has_key("building:part"))) {
			return;
		}
*/
		go_buildings(mg, relation);
		return;

		for (const auto &sn : relation.subitems<osmium::Way>()) {
			way(sn);
		}
	}
};
#endif

namespace
{
using MemberRole = arnis::ProcessedMemberRole;

bool closed_ring(const arnis::ProcessedWay &way)
{
	if (way.nodes.size() < 3)
		return false;
	const auto &first = way.nodes.front();
	const auto &last = way.nodes.back();
	return first.id == last.id || (first.x == last.x && first.z == last.z);
}

bool mostly_inside(const std::vector<arnis::ProcessedNode> &ring,
		const std::vector<arnis::ProcessedNode> &around)
{
	return arnis::element_processing::mostly_inside(
			ring, around, [](const arnis::ProcessedNode &point) {
				return std::pair<std::int32_t, std::int32_t>{point.x, point.z};
			});
}

// fm: Keep one model anchor and footprint on the extract-wide source element
// before osmium.cpp builds clipped chunk views. Rust uses this to keep a large
// model and every building hidden under it aligned across streaming boundaries.
struct ModelFootprint
{
	std::int64_t sum_x = 0;
	std::int64_t sum_z = 0;
	std::int64_t count = 0;
	int min_x = std::numeric_limits<int>::max();
	int min_z = std::numeric_limits<int>::max();
	int max_x = std::numeric_limits<int>::lowest();
	int max_z = std::numeric_limits<int>::lowest();

	void add(const arnis::ProcessedNode &node)
	{
		sum_x += node.x;
		sum_z += node.z;
		++count;
		min_x = std::min(min_x, node.x);
		min_z = std::min(min_z, node.z);
		max_x = std::max(max_x, node.x);
		max_z = std::max(max_z, node.z);
	}

	void write(arnis::tags_t &tags) const
	{
		if (count > 0)
			tags.insert_or_assign("arnis:model_footprint",
					std::to_string(sum_x / count) + " " + std::to_string(sum_z / count) +
							" " + std::to_string(min_x) + " " + std::to_string(min_z) +
							" " + std::to_string(max_x) + " " + std::to_string(max_z));
	}
};

bool needs_model_footprint(const arnis::tags_t &tags)
{
	return tags.contains("building") || tags.contains("building:part") ||
		   tags.contains("3dmr") || tags.contains("wikidata");
}
// ===

} // namespace

class MyHandler : public osmium::handler::Handler
{
public:
	MapgenEarth *mg{};
	std::vector<arnis::ProcessedElement> elements;
	std::unordered_set<std::uint64_t> seen_way_ids;
	std::unordered_set<std::uint64_t> seen_relation_ids;
	std::unordered_set<std::uint64_t> seen_node_ids;
	std::uint64_t unresolved_node_refs = 0;
	std::uint64_t total_node_refs = 0;
	std::uint64_t ways_missing_nodes = 0;
	std::unordered_map<std::uint64_t, arnis::NodeTags> tagged_node_tags;
	std::unordered_map<std::uint64_t, std::size_t> way_indices;
	struct PendingRelation
	{
		struct Way
		{
			std::uint64_t id;
			std::optional<arnis::ProcessedMemberRole> role;
			bool blank_role;
		};
		arnis::ProcessedRelation relation;
		std::vector<Way> ways;
	};
	std::vector<PendingRelation> pending_relations;

	void node(const osmium::Node &node)
	{
		// Rust only puts nodes with coordinates in nodes_map. In particular, do
		// not let an earlier incomplete duplicate hide a later located copy.
		if (!node.location())
			return;
		const auto id = static_cast<std::uint64_t>(node.id());
		if (!seen_node_ids.emplace(id).second)
			return;
		arnis::tags_t tags;
		for (const auto &tag : node.tags())
			tags.emplace(tag.key(), tag.value());
		arnis::osm_parser::filter_tags(tags);
		if (tags.empty())
			return;
		arnis::NodeTags shared_tags(std::move(tags));
		tagged_node_tags.emplace(id, shared_tags);
		arnis::WorldEditor editor;
		editor.mg = mg;
		editor.set_ground_origin(mg->node_min.X, mg->node_min.Z);
		const auto position = mg->ll_to_pos({static_cast<ll_t>(node.location().lat()),
				static_cast<ll_t>(node.location().lon())});
		const int x = position.X;
		const int z = position.Y;
		arnis::ProcessedNode processed_node;
		processed_node.id = id;
		processed_node.tags = shared_tags;
		processed_node.x = x;
		processed_node.z = z;
		processed_node.y = editor.node_to_position(node).Y;
		processed_node.latitude = node.location().lat();
		processed_node.longitude = node.location().lon();
		elements.emplace_back(std::move(processed_node));
	}

	void append_way(const osmium::Way &way)
	{
		const auto id = static_cast<std::uint64_t>(way.id());
		if (!seen_way_ids.emplace(id).second)
			return;

		arnis::WorldEditor editor;
		editor.mg = mg;
		editor.set_ground_origin(mg->node_min.X, mg->node_min.Z);
		arnis::ProcessedWay processed_way;
		processed_way.id = id;
		std::vector<std::uint64_t> source_node_refs;
		for (const auto &tag : way.tags())
			processed_way.tags.emplace(tag.key(), tag.value());
		arnis::osm_parser::filter_tags(processed_way.tags);
		bool way_missing_nodes = false;
		for (const auto &node : way.nodes()) {
			++total_node_refs;
			if (!node.location()) {
				if (!way_missing_nodes) {
					// Until this point every source ref is represented by a processed
					// node. Materialize the full topology only for ways that actually
					// lose a node while resolving locations.
					source_node_refs.reserve(way.nodes().size());
					for (const auto &processed_node : processed_way.nodes)
						source_node_refs.push_back(processed_node.id);
				}
				source_node_refs.push_back(static_cast<std::uint64_t>(node.ref()));
				++unresolved_node_refs;
				way_missing_nodes = true;
				continue;
			}
			if (way_missing_nodes)
				source_node_refs.push_back(static_cast<std::uint64_t>(node.ref()));
			arnis::ProcessedNode processed_node;
			const auto node_id = static_cast<std::uint64_t>(node.ref());
			if (const auto found = tagged_node_tags.find(node_id);
					found != tagged_node_tags.end())
				processed_node.tags = found->second;
			const auto [x, z] = editor.node_to_xz(node);
			processed_node.x = x;
			processed_node.z = z;
			processed_node.y = editor.node_to_position(node).Y;
			if (node.location()) {
				processed_node.latitude = node.location().lat();
				processed_node.longitude = node.location().lon();
			}
			processed_node.id = node_id;
			processed_way.nodes.emplace_back(std::move(processed_node));
		}
		ways_missing_nodes += way_missing_nodes;
		// Resolved ways already retain the same node IDs in `nodes`; keep a
		// separate topology list only for ways where unresolved refs were dropped.
		if (way_missing_nodes)
			processed_way.source_node_refs = std::move(source_node_refs);
		const bool closed_field =
				processed_way.nodes.size() >= 3 &&
				(processed_way.nodes.front().id == processed_way.nodes.back().id ||
						(processed_way.nodes.front().x == processed_way.nodes.back().x &&
								processed_way.nodes.front().z ==
										processed_way.nodes.back().z));
		if (processed_way.tags.get("landuse") == "farmland" && closed_field) {
			if (const auto frame = arnis::field_texture::frame_tag(processed_way.nodes))
				processed_way.tags.insert_or_assign(frame->first, frame->second);
		}
		// fm: This tag must be calculated from whole source geometry, before
		// chunk views clip the way and alter its centroid.
		if (needs_model_footprint(processed_way.tags)) {
			ModelFootprint footprint;
			for (const auto &node : processed_way.nodes)
				footprint.add(node);
			footprint.write(processed_way.tags);
		}
		// ===
		arnis::fortifications::mark_grounds_area(
				processed_way.tags, {processed_way.nodes}, {});
		// This handler populates an extract-wide cache shared by many mapchunks.
		// Keep source geometry here: clipping to the first caller's mapchunk loses
		// all the other chunks' buildings/roads before their views are constructed.
		// The chunk element-selection pass below performs the bounded clipping.
		way_indices.emplace(id, elements.size());
		elements.emplace_back(std::move(processed_way));
	}

	void way(const osmium::Way &way) { append_way(way); }

	void relation(const osmium::Relation &relation)
	{
		const auto id = static_cast<std::uint64_t>(relation.id());
		if (!seen_relation_ids.emplace(id).second)
			return;
		arnis::ProcessedRelation processed;
		processed.id = id;
		for (const auto &tag : relation.tags())
			processed.tags.emplace(tag.key(), tag.value());
		arnis::osm_parser::filter_tags(processed.tags);
		const auto type = processed.tags.get("type");
		// fm: A piste route carries the tags used to render its otherwise untagged
		// member ways. Rust applies these before processing the ways; libosmium
		// presents relations after ways, so fill the same missing tags here.
		if (type == "route" && processed.tags.get("route") == "piste") {
			std::vector<std::pair<std::string, std::string>> inherited;
			for (const auto *key :
					{"piste:type", "piste:difficulty", "piste:grooming", "piste:width"}) {
				if (const auto value = processed.tags.find(key);
						value != processed.tags.end())
					inherited.emplace_back(key, value->second);
			}
			if (const auto value = processed.tags.find("piste:name");
					value != processed.tags.end())
				inherited.emplace_back("piste:name", value->second);
			else if (const auto value = processed.tags.find("name");
					value != processed.tags.end())
				inherited.emplace_back("piste:name", value->second);
			if (const auto value = processed.tags.find("piste:ref");
					value != processed.tags.end())
				inherited.emplace_back("piste:ref", value->second);
			else if (const auto value = processed.tags.find("ref");
					value != processed.tags.end())
				inherited.emplace_back("piste:ref", value->second);
			const bool has_type = std::any_of(inherited.begin(), inherited.end(),
					[](const auto &tag) { return tag.first == "piste:type"; });
			if (has_type) {
				for (const auto &member : relation.members()) {
					if (member.type() != osmium::item_type::way)
						continue;
					const auto found =
							way_indices.find(static_cast<std::uint64_t>(member.ref()));
					if (found == way_indices.end())
						continue;
					auto &way_tags = elements[found->second].as_way().tags;
					for (const auto &[key, value] : inherited)
						way_tags.try_emplace(key, value);
				}
			}
			return;
		}
		// ===
		if (type != "multipolygon" && type != "building")
			return;
		const bool building_relation = type == "building" ||
									   processed.tags.contains("building") ||
									   processed.tags.contains("building:part");
		PendingRelation pending;
		pending.relation = std::move(processed);
		for (const auto &member : relation.members()) {
			const auto member_id = static_cast<std::uint64_t>(member.ref());
			std::string member_type;
			switch (member.type()) {
			case osmium::item_type::node:
				member_type = "node";
				break;
			case osmium::item_type::way:
				member_type = "way";
				break;
			case osmium::item_type::relation:
				member_type = "relation";
				break;
			default:
				continue;
			}
			pending.relation.source_members.push_back(
					{member_type, member_id, std::string(member.role())});
			if (member.type() != osmium::item_type::way)
				continue;
			const auto way_id = member_id;
			const auto found = way_indices.find(way_id);
			if (found == way_indices.end())
				continue;
			std::string role = member.role();
			const auto first = role.find_first_not_of(" \t\r\n");
			const auto last = role.find_last_not_of(" \t\r\n");
			role = first == std::string::npos ? std::string{}
											  : role.substr(first, last - first + 1);
			std::transform(role.begin(), role.end(), role.begin(),
					[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			std::optional<arnis::ProcessedMemberRole> processed_role;
			if (role == "outer" || role == "outline")
				processed_role = arnis::ProcessedMemberRole::Outer;
			else if (role == "inner")
				processed_role = arnis::ProcessedMemberRole::Inner;
			else if (role == "part" && type == "building")
				processed_role = arnis::ProcessedMemberRole::Part;
			// Rust treats a `part` member as a building part only on
			// type=building relations. On a building multipolygon it is not
			// an outer ring either, so do not let the generic building fallback
			// turn it into one.
			else if (building_relation && role != "part")
				processed_role = arnis::ProcessedMemberRole::Outer;
			pending.ways.push_back({way_id, processed_role,
					role.empty() && type == "multipolygon" && !building_relation});
		}
		if (!pending.ways.empty())
			pending_relations.push_back(std::move(pending));
	}

	void finish_relations()
	{
		// Keep one immutable source way for every relation that references it,
		// matching Rust's Arc-backed ways_map. Relations that need clipping get
		// their own way below, just as the Rust parser creates a new Arc there.
		std::unordered_map<std::uint64_t, std::shared_ptr<arnis::ProcessedWay>>
				shared_relation_ways;
		// fm: Match Rust's repeating_outers pass after all role inference is done.
		std::unordered_set<std::uint64_t> repeated_area_outer_ids;
		// ===
		for (auto &pending : pending_relations) {
			std::vector<std::shared_ptr<arnis::ProcessedWay>> member_ways(
					pending.ways.size());
			std::vector<std::optional<MemberRole>> roles(pending.ways.size());
			for (std::size_t i = 0; i < pending.ways.size(); ++i) {
				const auto &pending_way = pending.ways[i];
				const auto found = way_indices.find(pending_way.id);
				if (found == way_indices.end())
					continue;
				auto [shared, inserted] =
						shared_relation_ways.try_emplace(pending_way.id);
				if (inserted)
					shared->second = std::make_shared<arnis::ProcessedWay>(
							elements[found->second].as_way());
				member_ways[i] = shared->second;
				roles[i] = pending_way.role;
			}
			// Rust resolves a blank role geometrically for multipolygons: open
			// pieces must join a ring end-to-end, while closed rings use nesting
			// parity. Leave isolated blank ways out of the relation.
			std::unordered_map<std::uint64_t, std::size_t> end_degree;
			std::unordered_map<std::uint64_t, std::vector<MemberRole>>
					explicit_roles_at_end;
			for (std::size_t i = 0; i < member_ways.size(); ++i) {
				if ((!roles[i] && !pending.ways[i].blank_role) || !member_ways[i] ||
						member_ways[i]->nodes.size() < 2 || closed_ring(*member_ways[i]))
					continue;
				const auto &nodes = member_ways[i]->nodes;
				for (const auto id : {nodes.front().id, nodes.back().id}) {
					++end_degree[id];
					if (roles[i] && *roles[i] != MemberRole::Part)
						explicit_roles_at_end[id].push_back(*roles[i]);
				}
			}
			for (std::size_t i = 0; i < member_ways.size(); ++i) {
				if (!pending.ways[i].blank_role || !member_ways[i] ||
						member_ways[i]->nodes.size() < 2 || closed_ring(*member_ways[i]))
					continue;
				const auto &nodes = member_ways[i]->nodes;
				const auto a = nodes.front().id, b = nodes.back().id;
				if (end_degree[a] != 2 || end_degree[b] != 2)
					continue;
				std::vector<MemberRole> adjacent;
				for (const auto id : {a, b})
					if (const auto it = explicit_roles_at_end.find(id);
							it != explicit_roles_at_end.end())
						adjacent.insert(
								adjacent.end(), it->second.begin(), it->second.end());
				roles[i] =
						!adjacent.empty() && std::all_of(adjacent.begin(), adjacent.end(),
													 [](MemberRole role) {
														 return role == MemberRole::Inner;
													 })
								? MemberRole::Inner
								: MemberRole::Outer;
			}
			std::vector<std::pair<std::optional<std::size_t>,
					std::vector<arnis::ProcessedNode>>>
					closed_containers;
			std::vector<std::vector<arnis::ProcessedNode>> resolved_outer_pieces;
			std::vector<std::vector<arnis::ProcessedNode>> resolved_inner_pieces;
			for (std::size_t i = 0; i < member_ways.size(); ++i) {
				if (!member_ways[i] || !roles[i] || *roles[i] == MemberRole::Part ||
						closed_ring(*member_ways[i]))
					continue;
				auto &ring_sets = *roles[i] == MemberRole::Inner ? resolved_inner_pieces
																 : resolved_outer_pieces;
				ring_sets.push_back(member_ways[i]->nodes);
			}
			arnis::merge_way_segments(resolved_outer_pieces);
			arnis::merge_way_segments(resolved_inner_pieces);
			for (const auto *ring_set : {&resolved_outer_pieces, &resolved_inner_pieces})
				for (const auto &ring : *ring_set)
					// Match Rust's container predicate: a closed polygon has at least
					// four entries including its repeated first-node endpoint.
					if (ring.size() >= 4 && ring.front().id == ring.back().id)
						closed_containers.emplace_back(std::nullopt, ring);
			for (std::size_t i = 0; i < member_ways.size(); ++i) {
				if (!member_ways[i] || !closed_ring(*member_ways[i]) ||
						(!roles[i] && !pending.ways[i].blank_role) ||
						(roles[i] && *roles[i] == MemberRole::Part))
					continue;
				closed_containers.emplace_back(i, member_ways[i]->nodes);
			}
			for (std::size_t i = 0; i < member_ways.size(); ++i) {
				if (!pending.ways[i].blank_role || !member_ways[i] ||
						!closed_ring(*member_ways[i]))
					continue;
				std::size_t containing = 0;
				for (const auto &[member_index, ring] : closed_containers) {
					if (member_index == i)
						continue;
					if (mostly_inside(member_ways[i]->nodes, ring))
						++containing;
				}
				roles[i] = containing % 2 ? MemberRole::Inner : MemberRole::Outer;
			}
			for (std::size_t i = 0; i < member_ways.size(); ++i) {
				if (member_ways[i] && roles[i])
					pending.relation.members.emplace_back(member_ways[i], *roles[i]);
			}
			const auto &tags = pending.relation.tags;
			if (tags.get("landuse") == "farmland") {
				for (std::size_t i = 0; i < member_ways.size(); ++i) {
					if (!member_ways[i] || !roles[i] || *roles[i] != MemberRole::Outer ||
							!closed_ring(*member_ways[i]))
						continue;
					if (const auto frame = arnis::field_texture::frame_tag(
								member_ways[i]->nodes))
						member_ways[i]->tags.insert_or_assign(
								frame->first, frame->second);
				}
			}
			const auto man_made = tags.get("man_made");
			// fm: Golf-course relations need their outer member rings assembled before
			// the per-relation golf renderer can rasterize them.
			const bool filled_area =
					tags.contains("natural") || tags.contains("piste:type") ||
					tags.contains("landuse") || tags.contains("leisure") ||
					arnis::element_processing::parking_lots::is_surface_lot(tags) ||
					arnis::camp_sites::claims(tags) || arnis::cemetery::claims(tags) ||
					arnis::element_processing::relation_area(tags) ==
							arnis::element_processing::RelationArea::Golf ||
					(man_made == "pier" || man_made == "breakwater" ||
							man_made == "groyne") ||
					tags.get("highway") == "pedestrian";
			// ===
			const bool water_area =
					tags.contains("water") ||
					(tags.get("natural") == "water" || tags.get("natural") == "bay") ||
					tags.get("waterway") == "dock";
			const bool building_area =
					tags.contains("building") || tags.contains("building:part");
			const auto is_open = [](const arnis::ProcessedWay &way) {
				if (way.nodes.size() < 3)
					return true;
				const auto &first = way.nodes.front();
				const auto &last = way.nodes.back();
				return first.id != last.id && (first.x != last.x || first.z != last.z);
			};
			const bool needs_ring_assembly =
					!water_area && !building_area && tags.get("type") == "multipolygon" &&
					filled_area &&
					std::any_of(pending.relation.members.begin(),
							pending.relation.members.end(), [&](const auto &member) {
								return member.role != arnis::ProcessedMemberRole::Part &&
									   is_open(*member.way);
							});
			if (needs_ring_assembly) {
				std::vector<std::vector<arnis::ProcessedNode>> outer_rings;
				std::vector<std::vector<arnis::ProcessedNode>> inner_rings;
				for (const auto &member : pending.relation.members) {
					auto *rings = member.role == arnis::ProcessedMemberRole::Outer
										  ? &outer_rings
								  : member.role == arnis::ProcessedMemberRole::Inner
										  ? &inner_rings
										  : nullptr;
					if (rings && member.way->nodes.size() >= 2)
						rings->push_back(member.way->nodes);
				}
				// Share the same Rust-parity segment merger used by the land and water
				// override paths, keeping multipolygon ring closure rules in one place.
				arnis::merge_way_segments(outer_rings);
				arnis::merge_way_segments(inner_rings);
				std::vector<arnis::ProcessedMember> assembled;
				for (const auto &[role, rings] :
						{std::pair{arnis::ProcessedMemberRole::Outer, &outer_rings},
								std::pair{arnis::ProcessedMemberRole::Inner,
										&inner_rings}}) {
					std::size_t ring_index = 0;
					for (auto ring : *rings) {
						const std::size_t current_index = ring_index++;
						if (ring.size() < 3)
							continue;
						const auto &first = ring.front();
						const auto &last = ring.back();
						if (first.id != last.id) {
							if (std::abs(first.x - last.x) > 1 ||
									std::abs(first.z - last.z) > 1)
								continue;
							ring.push_back(first);
						}
						if (ring.size() < 4)
							continue;
						arnis::ProcessedWay way;
						way.id = (std::uint64_t{1} << 61) |
								 ((pending.relation.id & ((std::uint64_t{1} << 45) - 1))
										 << 16) |
								 (role == arnis::ProcessedMemberRole::Inner ? (1U << 15)
																			: 0U) |
								 (current_index & 0x7fff);
						way.nodes = std::move(ring);
						if (role == arnis::ProcessedMemberRole::Outer &&
								tags.get("landuse") == "farmland") {
							if (const auto frame =
											arnis::field_texture::frame_tag(way.nodes))
								way.tags.insert_or_assign(frame->first, frame->second);
						}
						assembled.push_back({std::move(way), role});
					}
				}
				pending.relation.members = std::move(assembled);
			}
			if (arnis::fortifications::is_castle_grounds(pending.relation.tags)) {
				std::vector<std::vector<arnis::ProcessedNode>> castle_outer_rings;
				std::vector<std::vector<arnis::ProcessedNode>> castle_inner_rings;
				bool complete_roles = true;
				for (std::size_t i = 0; i < pending.ways.size(); ++i) {
					const auto role = roles[i];
					if (pending.ways[i].blank_role || (role && !member_ways[i])) {
						complete_roles = false;
						break;
					}
					if (!role || !member_ways[i])
						continue;
					auto *rings = *role == arnis::ProcessedMemberRole::Outer
										  ? &castle_outer_rings
								  : *role == arnis::ProcessedMemberRole::Inner
										  ? &castle_inner_rings
										  : nullptr;
					if (rings)
						rings->push_back(member_ways[i]->nodes);
				}
				if (complete_roles)
					arnis::fortifications::mark_grounds_area(pending.relation.tags,
							castle_outer_rings, castle_inner_rings);
				else
					arnis::fortifications::mark_grounds_area(
							pending.relation.tags, {}, {});
			}
			const bool holed = std::any_of(pending.relation.members.begin(),
					pending.relation.members.end(), [](const auto &member) {
						return member.role == arnis::ProcessedMemberRole::Inner;
					});
			// fm: As with ways, compute this from the whole relation before any
			// chunk-specific member clipping is performed.
			if (needs_model_footprint(pending.relation.tags)) {
				ModelFootprint footprint;
				for (const auto &member : pending.relation.members)
					for (const auto &node : member.way->nodes)
						footprint.add(node);
				footprint.write(pending.relation.tags);
			}
			// ===
			// fm: Rust removes only redundant standalone closed area ways. Do not
			// strip tag values in place: a differently classified outer may still
			// represent an independent water or land-use feature.
			const auto area_kind = arnis::element_processing::relation_area(tags);
			if (holed && area_kind &&
					arnis::element_processing::relation_area_draws_area(
							*area_kind, tags)) {
				for (std::size_t i = 0; i < member_ways.size(); ++i) {
					if (!member_ways[i] || !roles[i] ||
							*roles[i] != arnis::ProcessedMemberRole::Outer ||
							!closed_ring(*member_ways[i]))
						continue;
					if (arnis::osm_parser::repeats_relation_area_tags(
								member_ways[i]->tags, tags))
						repeated_area_outer_ids.insert(member_ways[i]->id);
				}
			}
			// ===
			if (!pending.relation.members.empty())
				elements.emplace_back(std::move(pending.relation));
		}
		elements.erase(std::remove_if(elements.begin(), elements.end(),
							   [&](const auto &element) {
								   return element.is_way() &&
										  (element.as_way().nodes.empty() ||
												  repeated_area_outer_ids.contains(
														  element.as_way().id));
							   }),
				elements.end());
		// Rust lays out every lot while the full source outline and parking aisles are still
		// available. The tag survives chunk clipping, keeping stall rows aligned across chunks.
		arnis::element_processing::parking_lots::lay_out_whole_lots(elements);
		if (unresolved_node_refs > 0) {
			const double percent =
					100.0 * unresolved_node_refs /
					static_cast<double>(std::max<std::uint64_t>(1, total_node_refs));
			std::ostringstream message;
			message << std::fixed << std::setprecision(1) << percent;
			warningstream
					<< "Earth: " << unresolved_node_refs << " of " << total_node_refs
					<< " way node references (" << message.str()
					<< "%) could not be resolved, affecting " << ways_missing_nodes
					<< " ways. Areas missing a corner cannot be filled; this may indicate "
					   "an incomplete OSM response.\n";
		}
	}
};

namespace earth_osmium_detail
{

arnis::Args earth_arnis_args()
{
	// Freeminer owns the application cache directory; all Arnis providers derive
	// their cache subdirectories from this one configured base.
	::arnis::cache::set_base_directory(
			std::filesystem::path(porting::path_cache) / "earth" / "arnis");
	// Assets are installed independently from the executable and cache tree.
	::arnis::assets::set_base_directory(
			std::filesystem::path(porting::path_share) / "assets" / "arnis");
	::arnis::Args arnis;
	arnis.lidar = true;
	arnis.use_3d = true;
	arnis.interior = true;
	arnis.roof = true;
	arnis.signage = ::arnis::SignageLevel::Full;
	arnis.moving_vehicles = true;
	arnis.moving_cars = true;
	arnis.traffic_lights = true;
	arnis.fillground = true;
	arnis.disable_height_limit = true;
	arnis.building_facades = true;
	arnis.facade_detail = ::arnis::FacadeDetail::High;
	arnis.caves = true;
	// Match Rust's default. The shared canopy cache keeps this single raster
	// available across chunk-generation threads without per-thread downloads.
	arnis.canopy_height = true;
	arnis.pedestrians = true;

	const ::arnis::Args freeminer_defaults = arnis;

	// Settings::getNoEx only exposes strings, so parse values here while leaving
	// Args defaults intact whenever a setting is absent or malformed.
	const auto get_setting = [](const char *name, std::string &value) {
		return g_settings && g_settings->getNoEx(std::string("arnis.") + name, value);
	};
	const auto read_bool = [&](const char *name, bool &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		std::transform(raw.begin(), raw.end(), raw.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (raw == "true" || raw == "yes" || raw == "1" || raw == "on")
			value = true;
		else if (raw == "false" || raw == "no" || raw == "0" || raw == "off")
			value = false;
	};
	const auto read_int = [&](const char *name, int &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		char *end = nullptr;
		errno = 0;
		const long parsed = std::strtol(raw.c_str(), &end, 10);
		while (end && std::isspace(static_cast<unsigned char>(*end)))
			++end;
		if (errno != ERANGE && end != raw.c_str() && end && *end == '\0' &&
				parsed >= std::numeric_limits<int>::min() &&
				parsed <= std::numeric_limits<int>::max())
			value = static_cast<int>(parsed);
	};
	const auto read_optional_u64 = [&](const char *name,
										   std::optional<std::uint64_t> &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		const auto first = raw.find_first_not_of(" \t\n\r\f\v");
		if (first == std::string::npos || raw[first] == '-')
			return;
		char *end = nullptr;
		errno = 0;
		const auto parsed = std::strtoull(raw.c_str(), &end, 10);
		while (end && std::isspace(static_cast<unsigned char>(*end)))
			++end;
		if (errno != ERANGE && end != raw.c_str() && end && *end == '\0')
			value = static_cast<std::uint64_t>(parsed);
	};
	// fm: Expose the native Arnis tile-pipeline resource hints as settings.
	const auto read_optional_u32 = [&](const char *name,
										   std::optional<std::uint32_t> &value) {
		std::optional<std::uint64_t> parsed;
		read_optional_u64(name, parsed);
		if (parsed && *parsed > 0 && *parsed <= std::numeric_limits<std::uint32_t>::max())
			value = static_cast<std::uint32_t>(*parsed);
	};
	// ===
	const auto read_optional_i32 = [&](const char *name,
										   std::optional<std::int32_t> &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		char *end = nullptr;
		errno = 0;
		const long long parsed = std::strtoll(raw.c_str(), &end, 10);
		while (end && std::isspace(static_cast<unsigned char>(*end)))
			++end;
		if (errno != ERANGE && end != raw.c_str() && end && *end == '\0' &&
				parsed >= std::numeric_limits<std::int32_t>::min() &&
				parsed <= std::numeric_limits<std::int32_t>::max())
			value = static_cast<std::int32_t>(parsed);
	};
	const auto read_double = [&](const char *name, double &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		char *end = nullptr;
		const double parsed = std::strtod(raw.c_str(), &end);
		while (end && std::isspace(static_cast<unsigned char>(*end)))
			++end;
		if (end != raw.c_str() && end && *end == '\0' && std::isfinite(parsed))
			value = parsed;
	};
	const auto read_optional_double = [&](const char *name,
											  std::optional<double> &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		char *end = nullptr;
		const double parsed = std::strtod(raw.c_str(), &end);
		while (end && std::isspace(static_cast<unsigned char>(*end)))
			++end;
		if (end != raw.c_str() && end && *end == '\0' && std::isfinite(parsed))
			value = parsed;
	};
	const auto read_string = [&](const char *name, std::string &value) {
		std::string raw;
		if (get_setting(name, raw))
			value = std::move(raw);
	};
	const auto read_optional_string = [&](const char *name,
											  std::optional<std::string> &value) {
		std::string raw;
		if (get_setting(name, raw))
			value = std::move(raw);
	};
	const auto read_optional_bool = [&](const char *name, std::optional<bool> &value) {
		std::string raw;
		if (!get_setting(name, raw))
			return;
		std::transform(raw.begin(), raw.end(), raw.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (raw == "true" || raw == "yes" || raw == "1" || raw == "on")
			value = true;
		else if (raw == "false" || raw == "no" || raw == "0" || raw == "off")
			value = false;
	};

	// Keep the complete CLI-facing input/output option surface configurable for
	// library users embedding Arnis in Freeminer. These are intentionally
	// optional: an absent setting leaves the host-provided/default value intact.
	read_optional_string("file", arnis.file);
	read_optional_string("save_json_file", arnis.save_json_file);
	read_optional_string("path", arnis.path);
	read_optional_string("world_name", arnis.world_name);
	read_optional_u64("seed", arnis.seed);
	// fm: Match Rust's resource-budget options for embedded generation calls.
	read_optional_u32("threads", arnis.threads);
	read_optional_u64("ram_budget_mb", arnis.ram_budget_mb);
	// ===
	read_bool("bedrock", arnis.bedrock);
	read_bool("luanti", arnis.luanti);
	read_bool("vanilla_height", arnis.vanilla_height);
	read_optional_i32("min_y", arnis.min_y);
	read_optional_i32("max_y", arnis.max_y);

	// Core generation and terrain settings.
	read_double("scale", arnis.scale);
	read_double("height_multiplier", arnis.height_multiplier);
	read_double("flood_level", arnis.flood_level);
	read_double("celestial_latitude_degrees", arnis.celestial_latitude_degrees);
	read_int("ground_level", arnis.ground_level);
	read_double("rotation", arnis.rotation);
	read_bool("align_to_streets", arnis.align_to_streets);
	read_bool("use_3d", arnis.use_3d);
	{
		std::string prop_spec;
		if (get_setting("props", prop_spec)) {
			arnis::structures::PropSet props = arnis::structures::PropSet::none();
			std::string error;
			if (arnis::structures::PropSet::parse(prop_spec, props, &error))
				arnis.props = props;
			else
				warningstream << "Earth: ignoring invalid arnis.props setting: " << error
							  << '\n';
		}
	}
	read_optional_double("props_min_scale", arnis.props_min_scale);
	read_bool("interior", arnis.interior);
	{
		std::optional<std::string> loot_table;
		read_optional_string("loot_table", loot_table);
		if (loot_table && !loot_table->empty())
			arnis.loot_table = std::filesystem::path(*loot_table);
	}
	read_bool("roof", arnis.roof);
	read_bool("fillground", arnis.fillground);
	read_bool("lowered_streets", arnis.lowered_streets);
	read_bool("disable_height_limit", arnis.disable_height_limit);
	read_bool("legacy_terrain", arnis.legacy_terrain);
	read_bool("legacy_trees", arnis.legacy_trees);
	read_bool("canopy_height", arnis.canopy_height);
	read_bool("lidar", arnis.lidar);
	read_bool("garden_detail", arnis.garden_detail);
	read_bool("measured_trees", arnis.measured_trees);
	read_bool("measured_heights", arnis.measured_heights);
	read_bool("measured_roofs", arnis.measured_roofs);
	{
		std::optional<std::uint64_t> max_mb;
		read_optional_u64("lidar_max_mb", max_mb);
		if (max_mb && *max_mb <= std::numeric_limits<std::uint32_t>::max())
			arnis.lidar_max_mb = static_cast<std::uint32_t>(*max_mb);
	}
	read_bool("overture", arnis.overture);
	read_bool("aws_only_elevation", arnis.aws_only_elevation);
	read_bool("city_boundaries", arnis.city_boundaries);
	read_bool("caves", arnis.caves);
	{
		std::string style;
		if (get_setting("cave_style", style)) {
			if (style == "vanilla")
				arnis.cave_style = ::arnis::CaveStyle::Vanilla;
			else if (style == "more-vanilla" || style == "more_vanilla")
				arnis.cave_style = ::arnis::CaveStyle::MoreVanilla;
			else if (style == "more-mix" || style == "more_mix")
				arnis.cave_style = ::arnis::CaveStyle::MoreMix;
			else if (style == "all-mix" || style == "all_mix")
				arnis.cave_style = ::arnis::CaveStyle::AllMix;
			else
				warningstream
						<< "Earth: ignoring unknown arnis.cave_style '" << style
						<< "' (expected vanilla, more-vanilla, all-mix or more-mix)\n";
		}
		std::string ores;
		if (get_setting("cave_ores", ores)) {
			if (ores == "normal")
				arnis.cave_ores = ::arnis::CaveOres::Normal;
			else if (ores == "more")
				arnis.cave_ores = ::arnis::CaveOres::More;
			else
				warningstream << "Earth: ignoring unknown arnis.cave_ores '" << ores
							  << "' (expected normal or more)\n";
		}
	}
	read_optional_u64("cave_seed", arnis.cave_seed);
	read_optional_i32("cave_datum_y", arnis.cave_datum_y);
	read_bool("disasters", arnis.disasters);
	read_bool("winter", arnis.winter);
	read_bool("post_apocalyptic", arnis.post_apocalyptic);
	{
		std::string christmas;
		if (get_setting("christmas", christmas)) {
			if (christmas == "on")
				arnis.christmas = ::arnis::ChristmasMode::On;
			else if (christmas == "off")
				arnis.christmas = ::arnis::ChristmasMode::Off;
			else if (christmas == "auto")
				arnis.christmas = ::arnis::ChristmasMode::Auto;
			else
				warningstream << "Earth: ignoring unknown arnis.christmas '" << christmas
							  << "' (expected auto, on or off)\n";
		}
	}
	read_bool("body_gravity", arnis.body_gravity);
	read_bool("traffic_lights", arnis.traffic_lights);
	read_bool("discoveries", arnis.discoveries);
	read_bool("pause_menu", arnis.pause_menu);
	read_bool("zombie_outbreak", arnis.zombie_outbreak);
	read_bool("moving_vehicles", arnis.moving_vehicles);
	read_bool("moving_cars", arnis.moving_cars);
	read_bool("pedestrians", arnis.pedestrians);
	read_bool("rocks", arnis.scatter.rocks);
	read_double("rock_density", arnis.scatter.rock_density);
	read_bool("bushes", arnis.scatter.bushes);
	read_double("bush_density", arnis.scatter.bush_density);
	{
		std::string detail;
		if (get_setting("road_detail", detail))
			arnis.road_detail = ::arnis::road_detail::from_string(detail);
		std::string water_detail;
		if (get_setting("water_detail", water_detail) && water_detail == "scaled")
			arnis.water_detail = ::arnis::WaterDetail::Scaled;
		std::string river_bed;
		if (get_setting("river_bed", river_bed)) {
			if (river_bed == "v1")
				arnis.river_bed = ::arnis::RiverBed::V1;
			else if (river_bed == "off")
				arnis.river_bed = ::arnis::RiverBed::Off;
			else
				warningstream << "Earth: ignoring unknown arnis.river_bed '" << river_bed
							  << "' (expected off or v1)\n";
		}
	}
	read_bool("benchmark", arnis.benchmark);
	read_bool("debug", arnis.debug);
	if (arnis.vanilla_height) {
		std::string disable_height_setting;
		if (!get_setting("disable_height_limit", disable_height_setting))
			arnis.disable_height_limit = false;
	}
	{
		std::string mode;
		if (get_setting("mode", mode)) {
			arnis.mode = ::arnis::generation_mode_from_string(mode);
		} else {
			// `terrain` is the legacy boolean equivalent of `mode`. Keep it
			// configurable for existing Freeminer settings, while the richer
			// mode setting takes precedence when both are present.
			bool terrain = arnis.terrain;
			read_bool("terrain", terrain);
			arnis.mode = terrain ? ::arnis::GenerationMode::GeoTerrain
								 : ::arnis::GenerationMode::GeoOnly;
		}
	}
	arnis.apply_mode_defaults();
	{
		std::string body;
		if (get_setting("body", body))
			arnis.body = ::arnis::celestial_body_from_string(body);
	}
	{
		std::string projection;
		if (get_setting("projection", projection))
			arnis.projection =
					::arnis::projection::projection_kind_from_string(projection);
	}
	{
		std::string size;
		if (get_setting("max_tree_size", size))
			arnis.max_tree_size = ::arnis::trees::tree_size_from_string(size);
	}
	{
		std::string weights;
		if (get_setting("tree_size_weights", weights)) {
			std::string error;
			arnis.tree_size_weights = ::arnis::trees::SizeWeights::parse(weights, &error);
			if (!arnis.tree_size_weights)
				warningstream << "Earth: ignoring invalid arnis.tree_size_weights: "
							  << error << '\n';
		}
	}
	{
		std::string realm;
		if (get_setting("tree_realm", realm) && !realm.empty()) {
			std::transform(realm.begin(), realm.end(), realm.begin(),
					[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			static const std::unordered_set<std::string> valid_realms{"auto", "afr",
					"asn", "aus", "ena", "eur", "fl", "ind", "sam", "wna",
					"vanilla-plus"};
			if (valid_realms.contains(realm))
				arnis.tree_realm = std::move(realm);
			else
				warningstream << "Earth: ignoring unknown arnis.tree_realm '" << realm
							  << "'\n";
		}
	}
	{
		std::string directory;
		if (get_setting("tree_pack_dir", directory) && !directory.empty())
			arnis.tree_pack_dir = std::filesystem::path(std::move(directory));
	}
	{
		std::string mode;
		if (get_setting("tree_pack_mode", mode)) {
			std::transform(mode.begin(), mode.end(), mode.begin(),
					[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (mode == "add")
				arnis.tree_pack_mode = ::arnis::trees::TreePackMode::Add;
			else if (mode == "replace")
				arnis.tree_pack_mode = ::arnis::trees::TreePackMode::Replace;
			else
				warningstream << "Earth: ignoring unknown arnis.tree_pack_mode '" << mode
							  << "' (expected add or replace)\n";
		}
	}
	{
		std::string fields;
		if (get_setting("fields", fields))
			arnis.fields = ::arnis::field_texture::field_preset_from_string(fields);
	}
	{
		std::string climate_mode;
		if (get_setting("climate_mode", climate_mode)) {
			if (climate_mode == "per-position" || climate_mode == "per_position")
				arnis.climate_mode = ::arnis::climate::ClimateMode::PerPosition;
			else if (climate_mode == "origin")
				arnis.climate_mode = ::arnis::climate::ClimateMode::Origin;
			else
				warningstream << "Earth: ignoring unknown arnis.climate_mode '"
							  << climate_mode << "' (expected origin or per-position)\n";
		}
	}

	// Facade, Mapillary, signage, and Overture options.
	read_bool("building_facades", arnis.building_facades);
	read_optional_bool("mapillary_facades", arnis.mapillary_facades);
	read_bool("mapillary_probe", arnis.mapillary_probe);
	{
		int pixels = static_cast<int>(arnis.facade_px);
		read_int("facade_px", pixels);
		if (pixels >= 0)
			arnis.facade_px = static_cast<std::uint32_t>(pixels);
	}
	{
		std::string detail;
		if (get_setting("facade_detail", detail))
			arnis.facade_detail = ::arnis::facade_detail_from_string(detail);
	}
	{
		std::string mode;
		if (get_setting("mapillary_facade_mode", mode))
			arnis.mapillary_facade_mode = ::arnis::facade_mode_from_string(mode);
	}
	{
		std::string level;
		if (get_setting("signage", level))
			arnis.signage = ::arnis::signage_level_from_string(level);
	}
	{
		std::string source;
		if (get_setting("overture_source", source))
			arnis.overture_source = ::arnis::overture_source_from_string(source);
	}
	std::string mapillary_token;
	read_string("mapillary_token", mapillary_token);
	if (!mapillary_token.empty()) {
		if (!arnis.mapillary_facades.has_value())
			arnis.mapillary_facades = true;
		std::string probe_setting;
		if (!get_setting("mapillary_probe", probe_setting))
			arnis.mapillary_probe = true;
		arnis.mapillary_token = mapillary_token;
	}
	read_optional_string("mapillary_debug_dir", arnis.mapillary_debug_dir);
	read_optional_string("mapillary_facades_dir", arnis.mapillary_facades_dir);
	read_optional_string("mapillary_facade_debug_dir", arnis.mapillary_facade_debug_dir);
	read_string("mapillary_facade_debug_walls", arnis.mapillary_facade_debug_walls);
	read_optional_string("building_facades_dir", arnis.building_facades_dir);
	{
		std::string building_values;
		if (get_setting("building_values", building_values) && !building_values.empty())
			arnis.building_values = std::filesystem::path(std::move(building_values));
	}

	// Cave tuning and tree-library paths.
	read_optional_string("cave_biomes", arnis.cave_biomes);
	read_optional_string("cave_asset_pack", arnis.cave_asset_pack);
	read_string("downloader", arnis.downloader);
	read_optional_u64("max_downloads", arnis.max_downloads);
	read_string("osm_tiles_url", arnis.osm_tiles_url);
	read_bool("no_tile_archive", arnis.no_tile_archive);
	read_bool("bake_lighting", arnis.bake_lighting);
	read_bool("map_preview", arnis.map_preview);
	read_bool("map_item", arnis.map_item);
	read_bool("voxy_lod", arnis.voxy_lod);
	{
		std::string raw;
		if (get_setting("world_time", raw)) {
			char *end = nullptr;
			errno = 0;
			const long long parsed = std::strtoll(raw.c_str(), &end, 10);
			while (end && std::isspace(static_cast<unsigned char>(*end)))
				++end;
			if (errno != ERANGE && end != raw.c_str() && end && *end == '\0')
				arnis.world_time = static_cast<std::int64_t>(parsed);
		}
	}
	{
		std::optional<double> latitude;
		std::optional<double> longitude;
		read_optional_double("spawn_lat", latitude);
		read_optional_double("spawn_lng", longitude);
		arnis.spawn_lat = latitude;
		arnis.spawn_lng = longitude;
	}
	{
		std::string gamemode;
		if (get_setting("gamemode", gamemode))
			arnis.gamemode = ::arnis::game_mode_from_string(gamemode);
	}
	{
		std::string world_type;
		if (get_setting("world_type", world_type))
			arnis.world_type = world_type == "flat" ? ::arnis::WorldType::Flat
													: ::arnis::WorldType::Void;
	}
	{
		std::string mob_spawning;
		if (get_setting("mob_spawning", mob_spawning))
			arnis.mob_spawning = mob_spawning == "animals" ? ::arnis::MobSpawning::Animals
								 : mob_spawning == "all"   ? ::arnis::MobSpawning::All
														   : ::arnis::MobSpawning::Off;
	}
	{
		std::optional<double> seconds;
		read_optional_double("timeout", seconds);
		if (seconds && *seconds >= 0.0 &&
				*seconds <=
						static_cast<double>(std::numeric_limits<std::int64_t>::max()) /
								1000.0)
			arnis.timeout = std::chrono::milliseconds(
					static_cast<std::int64_t>(*seconds * 1000.0));
	}
	// Rust applies celestial defaults after parsing all CLI options. Keep the
	// settings-backed Freeminer adapter on the same path so a non-Earth body
	// cannot accidentally retain Earth-only providers or structure passes.
	arnis.apply_body_defaults();
	arnis.apply_mode_defaults();
	arnis.apply_feature_needs();
	arnis.apply_y_bounds();
	::arnis::net::set_max_requests(
			arnis.max_downloads ? static_cast<std::size_t>(std::min<std::uint64_t>(
										  *arnis.max_downloads,
										  std::numeric_limits<std::size_t>::max()))
								: ::arnis::net::MAX_CONCURRENT_REQUESTS);
	// A malformed or mutually incompatible optional setting must not disable
	// the entire Freeminer mapgen. Keep the host's known-good defaults and let
	// generation proceed; valid settings continue to override them normally.
	if (!arnis.valid()) {
		static std::once_flag invalid_settings_warning;
		std::call_once(invalid_settings_warning, [] {
			errorstream << "Earth: invalid or incompatible arnis.* settings; using "
						   "Freeminer Arnis defaults for this generation\n";
		});
		arnis = freeminer_defaults;
	}

	return arnis;
}

namespace
{
const auto floor01 = [](const auto &v, const float &div) { return floor(v * div) / div; };
}

std::string bboxToString(const ll &start, const ll &end)
{
	std::stringstream bboxs;
	bboxs << start.lon << "," << start.lat << "," << end.lon << "," << end.lat;
	return bboxs.str();
}

std::tuple<std::string, ll, ll> makeBbox(const ll &tc, int div)
{
	const ll start{floor01(tc.lat, div), floor01(tc.lon, div)};
	const ll end{floor01(tc.lat + (1.0 / div), div), floor01(tc.lon + (1.0 / div), div)};
	return {bboxToString(start, end), start, end};
}

bool extractFile(const std::string &path_name, const std::string &bbox,
		const std::string &filename);

std::string gridFile(double lat, double lon)
{
	static const auto folder = MapgenEarth::maps_holder->data_root;
	static const auto timestamp = []() {
		std::string ts = "latest";
		g_settings->getNoEx("earth_movisda_timestamp", ts);
		return ts;
	}();
	const auto lock = std::lock_guard(MapgenEarth::maps_holder->osm_http_lock);
	const auto grid_name = [](int lat_dec, int lon_dec, const std::string &ts,
								   bool ten_degree) {
		char buff[100];
		std::snprintf(buff, sizeof(buff), "%c%02d%c%03d%s-%s.osm.pbf",
				lat_dec >= 0 ? 'N' : 'S', abs(lat_dec), lon_dec <= 0 ? 'W' : 'E',
				abs(lon_dec), ten_degree ? "-10" : "", ts.c_str());
		return std::string{buff};
	};
	const auto grid_download = [&](const std::string &filename) {
		const auto path = folder + DIR_DELIM + filename;
		const auto url = "https://osm.download.movisda.io/grid/" + filename;
		multi_http_to_file_cdn("movisda_grid", filename, {url}, path);
		std::error_code error;
		if (!std::filesystem::is_regular_file(path, error) ||
				std::filesystem::file_size(path, error) == 0 || error)
			return std::string{};
		return path;
	};

	const int lat_dec = static_cast<int>(std::floor(lat));
	const int lon_dec = static_cast<int>(std::floor(lon));
	const auto one_degree = grid_name(lat_dec, lon_dec, timestamp, false);
	if (const auto path = grid_download(one_degree); !path.empty())
		return path;

	// Some tiles are only published as much larger 10 degree extracts. Clip the
	// requested 1 degree area out of the containing south-west tile.
	const int lat10 = static_cast<int>(std::floor(lat / 10.0)) * 10;
	const int lon10 = static_cast<int>(std::floor(lon / 10.0)) * 10;
	const auto bbox = std::get<0>(
			makeBbox(ll{static_cast<double>(lat_dec), static_cast<double>(lon_dec)}, 1));
	const auto extract = folder + DIR_DELIM + one_degree;
	const auto ten_degree = grid_name(lat10, lon10, timestamp, true);
	const auto source = grid_download(ten_degree);
	if (source.empty() || !extractFile(source, bbox, extract))
		return {};
	std::error_code error;
	if (!std::filesystem::is_regular_file(extract, error) ||
			std::filesystem::file_size(extract, error) == 0 || error)
		return {};
	actionstream << "OSM: using " << ten_degree << " for " << one_degree << "\n";
	return extract;
}

bool extractFile(const std::string &path_name, const std::string &bbox,
		const std::string &filename)
{
	if (std::filesystem::exists(filename)) {
		return true;
	}
	const auto lock = std::lock_guard(MapgenEarth::maps_holder->osm_extract_lock);
	if (std::filesystem::exists(filename)) {
		return true;
	}

	// Osmium opens the output without truncating an existing file. A previous
	// interrupted extraction can leave this temporary file behind, which makes
	// subsequent extractions fail (notably in Emscripten's persistent
	// filesystem).
	const auto temporary = filename + ".tmp";
	std::error_code remove_error;
	std::filesystem::remove(temporary, remove_error);
	if (remove_error) {
		return false;
	}

#if USE_OSMIUM_TOOL
	{
		verbosestream << "Extracting " << bbox << "\n";
		CommandExtract extract{{}};
		const std::vector<std::string> arguments{"--output-format", "pbf", "--strategy",
				"smart", "--option", "types=any", "--option",
				"complete-partial-relations=0", "--bbox", bbox, "--output", temporary,
				path_name};
		extract.setup(arguments);
		extract.run();
	}
#else
	{
		std::stringstream cmd;
		cmd << "osmium extract --output-format pbf --strategy smart --option types=any --option complete-partial-relations=0"
			<< "--bbox " << bbox << " --output " << temporary << " " << path_name;
		exec_to_string(cmd.str());
	}
#endif

	if (!std::filesystem::exists(temporary)) {
		return false;
	}

	std::error_code error_code;
	std::filesystem::rename(temporary, filename, error_code);
	return !error_code.value();
}

std::optional<double> earth_dimension_meters(const std::string &text)
{
	const char *begin = text.c_str();
	char *end = nullptr;
	const double value = std::strtod(begin, &end);
	if (end == begin || !std::isfinite(value) || value < 0.0)
		return std::nullopt;
	while (*end && std::isspace(static_cast<unsigned char>(*end)))
		++end;
	if ((*end == 'f' || *end == 'F') && (end[1] == 't' || end[1] == 'T'))
		return value * 0.3048;
	if (*end == '\'')
		return value * 0.3048;
	return value;
}

double earth_tag_number(const arnis::tags_t &tags, const char *key)
{
	const auto found = tags.find(key);
	if (found == tags.end())
		return 0.0;
	return earth_dimension_meters(found->second).value_or(0.0);
}

pos_t earth_authored_height_margin(const std::vector<arnis::ProcessedElement> &elements)
{
	if (elements.empty())
		return 0;
	// Covers inferred buildings, trees, signs, street lights, bridge layers and
	// rooftop details even when OSM has no explicit height tags.
	double max_height = 256.0;
	for (const auto &element : elements) {
		const auto &tags = element.tags();
		const double height = std::max({earth_tag_number(tags, "height"),
				earth_tag_number(tags, "building:height"),
				earth_tag_number(tags, "est_height")});
		const double min_height = earth_tag_number(tags, "min_height");
		const double roof_height = earth_tag_number(tags, "roof:height");
		const double levels = std::max(earth_tag_number(tags, "building:levels"),
				earth_tag_number(tags, "levels"));
		const double min_level = earth_tag_number(tags, "building:min_level");
		const double roof_levels = earth_tag_number(tags, "roof:levels");
		const double layer = earth_tag_number(tags, "layer");

		max_height = std::max(
				max_height, std::max(height + min_height + roof_height,
									(levels + min_level + roof_levels) * 6.0 + 16.0));
		max_height = std::max(max_height, layer * 8.0 + 64.0);

		const auto has_model_tag = [&tags](const char *key) {
			const auto found = tags.find(key);
			return found != tags.end() && !found->second.empty();
		};
		if (has_model_tag("wikidata") || has_model_tag("3dmr") ||
				has_model_tag("ref:3dmr") || has_model_tag("model") ||
				has_model_tag("model:uri"))
			max_height = std::max(max_height, 640.0);

		const std::string man_made = tags.get("man_made");
		if (man_made == "tower" || man_made == "communications_tower" ||
				man_made == "chimney" || man_made == "wind_turbine")
			max_height = std::max(max_height, 320.0);
	}
	// Generation can add roof ornaments and lights above the tagged height.
	const long double margin = std::ceil(max_height) + 64.0L;
	return margin >= static_cast<long double>(std::numeric_limits<pos_t>::max())
				   ? std::numeric_limits<pos_t>::max()
				   : static_cast<pos_t>(margin);
}

pos_t earth_element_terrain_max(MapgenEarth *mg,
		const std::vector<arnis::ProcessedElement> &elements, pos_t maximum)
{
	const auto update = [mg, &maximum](int x, int z) {
		if (x < std::numeric_limits<pos_t>::min() ||
				x > std::numeric_limits<pos_t>::max() ||
				z < std::numeric_limits<pos_t>::min() ||
				z > std::numeric_limits<pos_t>::max())
			return;
		maximum = std::max(
				maximum, mg->get_height(static_cast<pos_t>(x), static_cast<pos_t>(z), 0));
	};
	for (const auto &element : elements) {
		if (element.is_node()) {
			const auto &node = element.as_node();
			update(node.x, node.z);
		} else if (element.is_way()) {
			for (const auto &node : element.as_way().nodes)
				update(node.x, node.z);
		} else {
			for (const auto &member : element.as_relation().members)
				for (const auto &node : member.way->nodes)
					update(node.x, node.z);
		}
	}
	return maximum;
}

struct EarthElementBounds
{
	int min_x = std::numeric_limits<int>::max();
	int min_z = std::numeric_limits<int>::max();
	int max_x = std::numeric_limits<int>::lowest();
	int max_z = std::numeric_limits<int>::lowest();
	bool valid = false;
};

EarthElementBounds earth_element_bounds(const arnis::ProcessedElement &element)
{
	EarthElementBounds bounds;
	const auto include = [&bounds](int x, int z) {
		bounds.min_x = std::min(bounds.min_x, x);
		bounds.min_z = std::min(bounds.min_z, z);
		bounds.max_x = std::max(bounds.max_x, x);
		bounds.max_z = std::max(bounds.max_z, z);
		bounds.valid = true;
	};
	if (element.is_node()) {
		const auto &node = element.as_node();
		include(node.x, node.z);
	} else if (element.is_way()) {
		for (const auto &node : element.as_way().nodes)
			include(node.x, node.z);
	} else {
		for (const auto &member : element.as_relation().members)
			for (const auto &node : member.way->nodes)
				include(node.x, node.z);
	}
	return bounds;
}

bool earth_bounds_intersect(const EarthElementBounds &element, const XZBBox &bbox)
{
	return element.valid && element.max_x >= bbox.min_x() &&
		   element.min_x <= bbox.max_x() && element.max_z >= bbox.min_z() &&
		   element.min_z <= bbox.max_z();
}

std::optional<arnis::geographic::LLBBox> earth_elements_geographic_bounds(
		const std::vector<arnis::ProcessedElement> &elements)
{
	double min_lat = std::numeric_limits<double>::infinity();
	double min_lon = std::numeric_limits<double>::infinity();
	double max_lat = -std::numeric_limits<double>::infinity();
	double max_lon = -std::numeric_limits<double>::infinity();
	const auto include = [&](const arnis::ProcessedNode &node) {
		if (!std::isfinite(node.latitude) || !std::isfinite(node.longitude) ||
				node.latitude < -90.0 || node.latitude > 90.0 ||
				node.longitude < -180.0 || node.longitude > 180.0)
			return;
		min_lat = std::min(min_lat, node.latitude);
		min_lon = std::min(min_lon, node.longitude);
		max_lat = std::max(max_lat, node.latitude);
		max_lon = std::max(max_lon, node.longitude);
	};
	for (const auto &element : elements) {
		if (element.is_node()) {
			include(element.as_node());
		} else if (element.is_way()) {
			for (const auto &node : element.as_way().nodes)
				include(node);
		} else {
			for (const auto &member : element.as_relation().members)
				for (const auto &node : member.way->nodes)
					include(node);
		}
	}
	if (!std::isfinite(min_lat) || !std::isfinite(min_lon) || !std::isfinite(max_lat) ||
			!std::isfinite(max_lon))
		return std::nullopt;
	return arnis::geographic::LLBBox(min_lat, min_lon, max_lat, max_lon);
}

struct CachedArnisChunk
{
	std::once_flag elements_once;
	std::once_flag flood_once;
	std::once_flag footprints_once;
	std::mutex flood_wave_mutex;
	std::size_t active_generators = 0;
	bool flood_released = false;
	std::vector<arnis::ProcessedElement> elements;
	std::unique_ptr<arnis::FloodFillCache> flood_fill_cache;
	std::shared_ptr<arnis::BuildingFootprintBitmap> building_footprints;
};

struct CachedArnisExtract
{
	std::once_flag parse_once;
	// Auto-alignment is measured once from the complete parsed extract, then
	// reused by every chunk view derived from it.
	std::optional<double> settled_rotation;
	std::optional<arnis::cartesian::XZBBox> alignment_area;
	std::optional<arnis::geographic::LLBBox> alignment_geographic_area;
	// Stable region/material anchor shared by all chunk editors derived from this extract.
	std::optional<arnis::geographic::LLBBox> generation_geographic_area;
	// One extract-wide transform is shared by all chunk views. Keep the original
	// frame for inverse terrain sampling and the rotated outline mask.
	std::optional<arnis::Ground::RotationMask> rotation_mask;
	std::optional<XZBBox> native_rail_bounds;
	// Adjacent chunks must share topology, route tie-breaks, and rail grades.
	mutable std::once_flag native_rails_once;
	mutable std::shared_ptr<const arnis::railways::advtrains::RailNetwork> native_rails;
	// fm: Immutable profiles for complete OSM ways, unlike per-chunk clipping.
	mutable std::once_flag bridges_once;
	mutable std::shared_ptr<const arnis::bridges::BridgeContext> shared_bridges;
	// ===
	std::mutex chunks_mutex;
	std::unordered_map<EarthHorizontalKey, std::shared_ptr<CachedArnisChunk>,
			EarthHorizontalKeyHash>
			chunks;
	std::vector<arnis::ProcessedElement> elements;
	arnis::overture::OvertureHints overture_hints;
	std::vector<EarthElementBounds> element_bounds;
	std::unique_ptr<arnis::PreparedBuildingData> prepared_buildings;
	std::shared_ptr<arnis::mapillary::FacadeJob> facade_job;
	bool skip_osm = false;
	pos_t authored_max_y = std::numeric_limits<pos_t>::lowest();
};

std::optional<arnis::Ground::RotationMask> earth_rotation_mask(
		double angle_degrees, const arnis::cartesian::XZBBox &area)
{
	if (!std::isfinite(angle_degrees) ||
			std::abs(angle_degrees) <= std::numeric_limits<double>::epsilon())
		return std::nullopt;
	const double radians = -angle_degrees * M_PI / 180.0;
	return arnis::Ground::RotationMask{(area.min_x() + area.max_x()) / 2.0,
			(area.min_z() + area.max_z()) / 2.0, -std::sin(radians), std::cos(radians),
			area.min_x(), area.max_x(), area.min_z(), area.max_z()};
}

class FloodWaveGuard
{
	CachedArnisChunk &cached;

public:
	explicit FloodWaveGuard(CachedArnisChunk &cached) : cached(cached)
	{
		std::lock_guard<std::mutex> lock(cached.flood_wave_mutex);
		if (cached.flood_released) {
			auto args = earth_arnis_args();
			auto flood = arnis::FloodFillCache::precompute(cached.elements, args.timeout);
			flood.retain_entries();
			*cached.flood_fill_cache = std::move(flood);
			cached.flood_released = false;
		}
		++cached.active_generators;
	}

	~FloodWaveGuard()
	{
		std::lock_guard<std::mutex> lock(cached.flood_wave_mutex);
		if (--cached.active_generators == 0) {
			cached.flood_fill_cache->clear();
			cached.flood_released = true;
		}
	}

	FloodWaveGuard(const FloodWaveGuard &) = delete;
	FloodWaveGuard &operator=(const FloodWaveGuard &) = delete;
};

void generate_cached_arnis(
		MapgenEarth *mg, const CachedArnisExtract &tile, CachedArnisChunk &chunk)
{
	if ((!tile.skip_osm && chunk.elements.empty()) || !chunk.flood_fill_cache ||
			!chunk.building_footprints)
		return;
	auto args = earth_arnis_args();
	if (tile.settled_rotation) {
		args.rotation = *tile.settled_rotation;
		// The validation guard rejects a user-supplied rotation with this flag;
		// here the rotation has already been measured and settled for the extract.
		args.align_to_streets = false;
	}
	arnis::Ground ground;
	ground.mg = mg;
	ground.set_ground_level(args.ground_level);
	ground.elevation_enabled = args.terrain_enabled();
	if (ground.elevation_enabled) {
		const int origin_x = mg->node_min.X;
		const int origin_z = mg->node_min.Z;
		const auto rotation = tile.rotation_mask;
		ground.host_elevation = [mg, origin_x, origin_z, rotation](
										const arnis::XZPoint &point) {
			double world_x = static_cast<double>(point.x) + origin_x;
			double world_z = static_cast<double>(point.z) + origin_z;
			if (rotation) {
				const auto &mask = *rotation;
				const double dx = world_x - mask.cx;
				const double dz = world_z - mask.cz;
				world_x = dx * mask.cos + dz * mask.neg_sin + mask.cx;
				world_z = -dx * mask.neg_sin + dz * mask.cos + mask.cz;
			}
			return static_cast<int>(
					mg->get_height(static_cast<pos_t>(std::llround(world_x)),
							static_cast<pos_t>(std::llround(world_z)), 0));
		};
	}
	if (tile.rotation_mask)
		ground.set_rotation_mask(*tile.rotation_mask);
	arnis::WorldEditor editor;
	editor.set_generation_error_sink([](const std::string &message) {
		errorstream << "Earth: Arnis generation error: " << message << '\n';
	});
	editor.mg = mg;
	if (mg->projection.curved) {
		const auto anchor = mg->pos_to_ll((mg->node_min + mg->node_max) / 2);
		editor.projection_frame.bind(mg, anchor.lat, anchor.lon, 0.0);
	}
	editor.set_ground_origin(mg->node_min.X, mg->node_min.Z);
	// Entity/decal ownership must match block ownership so off-chunk signage
	// is rejected before terrain queries and PNG texture generation.
	editor.set_strict_bounds(
			mg->node_min.X, mg->node_min.Z, mg->node_max.X, mg->node_max.Z);
	// This merge state belongs to this generate_world invocation. Explicitly
	// cleared cells must survive later tile halos, but must not affect a later
	// chunk generation on the same MapgenEarth instance.
	auto tile_merge_state = std::make_shared<MapgenEarth::TileOverlayMergeState>();
	editor.set_tile_hooks(
			[mg](int min_x, int min_z, int max_x,
					int max_z) -> std::optional<MapgenEarth::TileOverlayId> {
				return mg->beginTileOverlay(min_x, min_z, max_x, max_z);
			},
			[mg, tile_merge_state](MapgenEarth::TileOverlayId id) {
				return mg->mergeTileOverlay(id, tile_merge_state);
			},
			true);
	editor.ground = &ground;
	// fm: Every clipped renderer must consume the same bridge geometry. Tower
	// parts and bridge approaches may be thousands of blocks outside this
	// chunk, so building independent short-bridge profiles here causes sunken
	// decks, generic pylons, and discontinuities at chunk boundaries.
	std::call_once(tile.bridges_once, [&]() {
		if (args.skip_osm() || tile.elements.empty())
			return;
		constexpr pos_t context_halo = 2304;
		const XZBBox source_bounds(mg->node_min.X - context_halo,
				mg->node_min.Z - context_halo, mg->node_max.X + context_halo,
				mg->node_max.Z + context_halo);
		std::vector<arnis::ProcessedElement> context_elements;
		for (std::size_t i = 0; i < tile.elements.size(); ++i)
			if (earth_osmium_detail::earth_bounds_intersect(
						tile.element_bounds[i], source_bounds))
				context_elements.push_back(tile.elements[i]);
		auto context = std::make_shared<arnis::bridges::BridgeContext>();
		context->outlines =
				arnis::bridge_styles::BridgeOutlineIndex::build(context_elements);
		const auto connectivity =
				arnis::highways::build_highway_connectivity_map(context_elements);
		context->structures = arnis::bridges::BridgeStructureMap::build(
				context_elements, editor, connectivity, context->outlines, args.scale);
		context->surface = arnis::bridges::BridgeSurfaceMap::build(
				context_elements, context->structures, args.scale);
		tile.shared_bridges = std::move(context);
	});
	// ===
	// Build once from uncut source ways and sample terrain in world coordinates.
	// Routing independently clipped ways changes endpoints and obstacles at seams.
	if (arnis::railways::advtrains::available()) {
		std::call_once(tile.native_rails_once, [&]() {
			if (tile.native_rail_bounds) {
				const auto local = arnis::railways::advtrains::bounded_rail_elements(
						tile.elements, *tile.native_rail_bounds);
				tile.native_rails =
						arnis::railways::advtrains::build_network(local, editor);
			} else {
				tile.native_rails =
						arnis::railways::advtrains::build_network(tile.elements, editor);
			}
		});
		editor.native_rail_network = tile.native_rails;
	}
	editor.set_schem_entity_sink(
			[mg](std::optional<MapgenEarth::TileOverlayId> tile_id, int x, int y, int z,
					const std::vector<std::uint8_t> &nbt) {
				return mg->queueGeneratedSchemEntity(tile_id, v3pos_t(x, y, z), nbt);
			},
			true);
	// Keep provider and projection bounds local to this chunk. The extract-wide
	// anchor below is separate and is used only for region-based style choices.
	const pos_t sample_y = ((mg->node_min + mg->node_max) / 2).Y;
	const std::array corners{
			mg->pos_to_ll(v3pos_t(mg->node_min.X, sample_y, mg->node_min.Z)),
			mg->pos_to_ll(v3pos_t(mg->node_max.X, sample_y, mg->node_min.Z)),
			mg->pos_to_ll(v3pos_t(mg->node_min.X, sample_y, mg->node_max.Z)),
			mg->pos_to_ll(v3pos_t(mg->node_max.X, sample_y, mg->node_max.Z))};
	double min_lat = corners.front().lat, max_lat = min_lat;
	double min_lon = corners.front().lon, max_lon = min_lon;
	for (const auto &corner : corners) {
		min_lat = std::min(min_lat, corner.lat);
		max_lat = std::max(max_lat, corner.lat);
		min_lon = std::min(min_lon, corner.lon);
		max_lon = std::max(max_lon, corner.lon);
	}
	editor.set_geographic_bounds(min_lat, max_lat, min_lon, max_lon);
	if (tile.generation_geographic_area) {
		const auto &area = *tile.generation_geographic_area;
		editor.set_geographic_anchor((area.min().lat() + area.max().lat()) * .5,
				(area.min().lng() + area.max().lng()) * .5);
	}
	// fm: Consume the shared profiles by unmodified OSM way ID.
	if (!arnis::generate_world(editor, chunk.elements, args, *chunk.flood_fill_cache,
				*chunk.building_footprints, true, tile.prepared_buildings.get(),
				tile.facade_job.get(), std::nullopt, tile.shared_bridges.get(),
				&tile.overture_hints, &tile.elements))
		// ===
		errorstream << "Earth: Arnis world generation failed; check generation options "
					   "and provider configuration\n";
	if (editor.native_rail_network) {
		for (auto id : editor.native_generated_rails) {
			const auto it = editor.native_rail_network->plans.find(id);
			if (it == editor.native_rail_network->plans.end())
				continue;
			const auto &plan = it->second;
			for (std::size_t i = 0; i < plan.line.size(); ++i) {
				const auto &[x, z] = plan.line[i];
				for (pos_t dy : {1, 2}) {
					if (dy == 2 && arnis::block_definitions::native_train_marker ==
										   arnis::block_definitions::AIR)
						continue;
					const v3pos_t p(x, plan.heights[i] + dy, z);
					if (p.X >= mg->node_min.X && p.X <= mg->node_max.X &&
							p.Y >= mg->node_min.Y && p.Y <= mg->node_max.Y &&
							p.Z >= mg->node_min.Z && p.Z <= mg->node_max.Z &&
							mg->vm->getNode(p).getContent() ==
									(dy == 1 ? plan.rails[i].getContent()
											 : arnis::block_definitions::
															native_train_marker
																	.getContent()))
						mg->generated_rail_positions.push_back(p);
				}
			}
		}
	}
}

} // namespace earth_osmium_detail

class hdl : public handler_i
{
	using index_t = osmium::index::map::SparseMemArray<osmium::unsigned_object_id_type,
			osmium::Location>;
	using cache_t = osmium::handler::NodeLocationsForWays<index_t>;

	const std::string path_name;
	// The input path identifies a reusable extracted OSM tile. Parsed/projected
	// elements are shared; bounded chunk views and their flood fills are cached
	// separately so each mapchunk does not dispatch the entire source tile.
	earth_osmium_detail::CachedArnisExtract cached;

public:
	hdl(MapgenEarth *mg, const std::string &path_name, const std::string &bbox) :
			path_name{path_name}
	{
		double min_lon, min_lat, max_lon, max_lat;
		if (std::sscanf(bbox.c_str(), "%lf,%lf,%lf,%lf", &min_lon, &min_lat, &max_lon,
					&max_lat) == 4 &&
				std::isfinite(min_lon) && std::isfinite(min_lat) &&
				std::isfinite(max_lon) && std::isfinite(max_lat) && min_lon < max_lon &&
				min_lat < max_lat) {
			const auto a = mg->ll_to_pos({min_lat, min_lon});
			const auto b = mg->ll_to_pos({max_lat, max_lon});
			cached.alignment_geographic_area.emplace(min_lat, min_lon, max_lat, max_lon);
			cached.generation_geographic_area = cached.alignment_geographic_area;
			cached.alignment_area =
					arnis::cartesian::XZBBox::rect_from_min_max(std::min(a.X, b.X),
							std::min(a.Y, b.Y), std::max(a.X, b.X), std::max(a.Y, b.Y));
			// Retain enough surrounding geometry for routes and junctions near an
			// extract edge, while excluding route-relation members many km away.
			constexpr std::int64_t halo = 2048;
			const auto safe = [](std::int64_t v) {
				return static_cast<std::int32_t>(std::clamp(v,
						std::int64_t(std::numeric_limits<std::int32_t>::min()),
						std::int64_t(std::numeric_limits<std::int32_t>::max())));
			};
			cached.native_rail_bounds.emplace(
					safe(std::int64_t(std::min(a.X, b.X)) - halo),
					safe(std::int64_t(std::min(a.Y, b.Y)) - halo),
					safe(std::int64_t(std::max(a.X, b.X)) + halo),
					safe(std::int64_t(std::max(a.Y, b.Y)) + halo));
		}
	}

	virtual ~hdl() = default;

	void apply(MapgenEarth *mg) override
	{
		if (!mg->vm) {
			errorstream << "wrong vm\n";
			return;
		}

		const EarthHorizontalKey key = mg->horizontalKey();
		const char *generation_stage = "Arnis setup";
		try {
			generation_stage = "OSM extract parsing and preparation";
			std::call_once(cached.parse_once, [&]() {
				auto args = earth_osmium_detail::earth_arnis_args();
				const bool can_settle_street_alignment =
						args.align_to_streets && args.rotation == 0.0 &&
						args.climate_mode != arnis::climate::ClimateMode::PerPosition &&
						!args.one_world_enabled() && !args.cave_zone_map;
				cached.skip_osm = args.skip_osm();
				if (cached.skip_osm) {
					// Rust does not load an OSM file below the object scale or for
					// non-Earth bodies, but still runs terrain generation. Preserve
					// that path here: an empty feature set must not short-circuit the
					// Arnis terrain pass. Keep enough of the vertical terrain extent
					// for generated vegetation and ground decorations to reach this
					// handler; authored OSM heights are absent by definition.
					const long double max_y =
							static_cast<long double>(mg->cachedOrComputeTerrainMaxY()) +
							256.0L;
					cached.authored_max_y =
							max_y >= static_cast<long double>(
											 std::numeric_limits<pos_t>::max())
									? std::numeric_limits<pos_t>::max()
									: static_cast<pos_t>(max_y);
					cached.prepared_buildings =
							std::make_unique<arnis::PreparedBuildingData>(
									arnis::prepare_building_data(cached.elements));
					if (cached.alignment_area)
						cached.rotation_mask = earth_osmium_detail::earth_rotation_mask(
								args.rotation, *cached.alignment_area);
					if (can_settle_street_alignment) {
						arnis::map_transformation::align::no_map(args);
						cached.settled_rotation = args.rotation;
					}
					return;
				}
				osmium::area::Assembler::config_type assembler_config;
				assembler_config.create_empty_areas = false;
				osmium::area::MultipolygonManager<osmium::area::Assembler> mp_manager{
						assembler_config};
				index_t index;
				cache_t node_cache{index};
				node_cache.ignore_errors();
				osmium::io::File file{path_name, "pbf"};
				{
					osmium::io::Reader relation_reader{
							file, osmium::osm_entity_bits::relation};
					osmium::apply(relation_reader, mp_manager);
					relation_reader.close();
					mp_manager.prepare_for_lookup();
				}
				osmium::io::Reader reader{file};
				const auto source_header = reader.header();
				const auto source_bounds = source_header.joined_boxes();
				std::optional<arnis::geographic::LLBBox> bbox;
				if (source_bounds.valid()) {
					bbox.emplace(source_bounds.bottom_left().lat(),
							source_bounds.bottom_left().lon(),
							source_bounds.top_right().lat(),
							source_bounds.top_right().lon());
					if (!cached.generation_geographic_area)
						cached.generation_geographic_area = bbox;
					const std::array<double, 4> geographic_bounds = {bbox->min().lat(),
							bbox->max().lat(), bbox->min().lng(), bbox->max().lng()};
					// Start while OSM elements are still being parsed. Rust starts the
					// facade job as soon as the requested bbox is known, allowing image
					// retrieval to overlap the other generation inputs.
					cached.facade_job =
							arnis::start_mapillary_facade_job(args, geographic_bounds);
				}
				MyHandler handler;
				handler.mg = mg;
				osmium::apply(reader, node_cache, handler,
						mp_manager.handler(
								[&handler](const osmium::memory::Buffer &area_buffer) {
									osmium::apply(area_buffer, handler);
								}));
				handler.finish_relations();
				cached.elements = std::move(handler.elements);
				if (!bbox) {
					bbox = earth_osmium_detail::earth_elements_geographic_bounds(
							cached.elements);
					if (!cached.generation_geographic_area)
						cached.generation_geographic_area = bbox;
					if (bbox) {
						const std::array<double, 4> geographic_bounds = {
								bbox->min().lat(), bbox->max().lat(), bbox->min().lng(),
								bbox->max().lng()};
						cached.facade_job = arnis::start_mapillary_facade_job(
								args, geographic_bounds);
					}
				}
				if (args.overture && !args.skip_objects()) {
					if (bbox) {
						try {
							actionstream
									<< "Earth: fetching Overture building data for cached OSM extract\n";
							auto overture = arnis::overture::fetch_overture_data(*bbox,
									arnis::projection::ProjectionSpec::from_args(args),
									args.debug, args.overture_source);
							for (auto &element : overture.elements) {
								if (!element.is_way())
									continue;
								auto &way = std::get<arnis::ProcessedWay>(
										static_cast<arnis::variant_t &>(element));
								for (auto &node : way.nodes) {
									if (!std::isfinite(node.latitude) ||
											!std::isfinite(node.longitude))
										continue;
									const auto position = mg->ll_to_pos(
											{static_cast<ll_t>(node.latitude),
													static_cast<ll_t>(node.longitude)});
									node.x = position.X;
									node.z = position.Y;
								}
							}
							cached.overture_hints = std::move(overture.hints);
							auto unique = arnis::overture::deduplicate_against_osm(
									std::move(overture.elements), cached.elements);
							const auto added = unique.size();
							cached.elements.insert(cached.elements.end(),
									std::make_move_iterator(unique.begin()),
									std::make_move_iterator(unique.end()));
							if (added)
								actionstream << "Earth: Overture added " << added
											 << " footprint(s)\n";
						} catch (const std::exception &e) {
							errorstream
									<< "Earth: Overture fetch failed; continuing with OSM data: "
									<< e.what() << '\n';
						}
					} else if (args.debug) {
						errorstream
								<< "Earth: Overture skipped; cached OSM extract has no geographic bounds\n";
					}
				}
				// fm: Runway suppression belongs to the shared highway preprocessing pass.
				std::vector<arnis::ProcessedElement> aircraft_filtered;
				const auto dropped = arnis::highways::drop_buildings_on_aircraft_pavement(
						cached.elements, aircraft_filtered, args.scale);
				if (dropped > 0)
					cached.elements = std::move(aircraft_filtered);
				// ===
				if (dropped > 0)
					actionstream << "Earth: skipped " << dropped
								 << " building(s) on aircraft pavement\n";
				// Rust lowers retained building outlines under their grouped parts
				// before survey or Overture heights are applied. Keep the ceiling tag
				// in the shared parsed elements so every generation chunk sees it.
				auto building_data = arnis::prepare_building_data(cached.elements);
				arnis::lower_outlines_under_parts(cached.elements, building_data);
				cached.prepared_buildings = std::make_unique<arnis::PreparedBuildingData>(
						std::move(building_data));
				// The flat-world terrain-max scan samples every X/Z column. On
				// curved projections that becomes a very expensive cube conversion
				// loop and does not describe a single horizontal ceiling.
				const pos_t terrain_max = earth_osmium_detail::earth_element_terrain_max(
						mg, cached.elements, std::numeric_limits<pos_t>::lowest());
				const pos_t margin = earth_osmium_detail::earth_authored_height_margin(
						cached.elements);
				const long double maximum =
						static_cast<long double>(terrain_max) + margin;
				cached.authored_max_y =
						maximum >= static_cast<long double>(
										   std::numeric_limits<pos_t>::max())
								? std::numeric_limits<pos_t>::max()
								: static_cast<pos_t>(maximum);
				// Rust priority-sorts before applying OSM ground overrides, but delays
				// ground-fill area ordering until shared generation indexes exist.
				arnis::sort_elements_by_priority(cached.elements);
				cached.element_bounds.reserve(cached.elements.size());
				for (const auto &element : cached.elements)
					cached.element_bounds.push_back(
							earth_osmium_detail::earth_element_bounds(element));
				if (can_settle_street_alignment) {
					if (cached.alignment_area) {
						auto area = *cached.alignment_area;
						if (args.shapes && cached.alignment_geographic_area) {
							std::string shape_error;
							const auto shaped =
									arnis::projection::ProjectionSpec::from_args(args)
											.shaped(*cached.alignment_geographic_area,
													area, *args.shapes, &shape_error);
							if (!shaped)
								throw std::runtime_error(
										"could not project alignment outline: " +
										shape_error);
							area = *shaped;
						}
						arnis::map_transformation::align::settle(
								args, cached.elements, area);
					} else {
						arnis::map_transformation::align::no_map(args);
					}
				}
				if (can_settle_street_alignment)
					cached.settled_rotation = args.rotation;

				// Rust transforms the complete parsed extract once, before any
				// per-chunk clipping. Doing this here gives all chunk views the same
				// rotation centre and prevents seams from independently rotated chunks.
				if (std::isfinite(args.rotation) &&
						std::abs(args.rotation) >
								std::numeric_limits<double>::epsilon()) {
					auto source_area = cached.alignment_area;
					if (source_area && args.shapes && cached.alignment_geographic_area) {
						std::string shape_error;
						const auto shaped =
								arnis::projection::ProjectionSpec::from_args(args).shaped(
										*cached.alignment_geographic_area, *source_area,
										*args.shapes, &shape_error);
						if (!shaped)
							throw std::runtime_error(
									"could not project rotation outline: " + shape_error);
						source_area = *shaped;
					}
					if (!source_area) {
						std::optional<std::array<int, 4>> bounds;
						for (const auto &element : cached.elements) {
							const auto b =
									earth_osmium_detail::earth_element_bounds(element);
							if (!b.valid)
								continue;
							if (!bounds)
								bounds = std::array<int, 4>{
										b.min_x, b.min_z, b.max_x, b.max_z};
							else {
								(*bounds)[0] = std::min((*bounds)[0], b.min_x);
								(*bounds)[1] = std::min((*bounds)[1], b.min_z);
								(*bounds)[2] = std::max((*bounds)[2], b.max_x);
								(*bounds)[3] = std::max((*bounds)[3], b.max_z);
							}
						}
						if (bounds)
							source_area = arnis::cartesian::XZBBox::rect_from_min_max(
									(*bounds)[0], (*bounds)[1], (*bounds)[2],
									(*bounds)[3]);
					}
					if (source_area) {
						const auto &area = *source_area;
						const double radians = -args.rotation * M_PI / 180.0;
						cached.rotation_mask = earth_osmium_detail::earth_rotation_mask(
								args.rotation, area);
						auto rotated_area = area;
						arnis::map_transformation::rotate::rotate_world(
								args.rotation, cached.elements, rotated_area);
						// Rust carries the rotated source outline into generation and clips
						// ways against it. The Freeminer adapter does per-chunk clipping
						// later, so first cut the shared extract to the same global outline;
						// otherwise features in the expanded AABB corners survive the turn.
						if (const auto outline = rotated_area.outline()) {
							XZBBox world_bounds(rotated_area.min_x(),
									rotated_area.min_z(), rotated_area.max_x(),
									rotated_area.max_z());
							world_bounds = world_bounds.with_outline(outline);
							cached.elements = arnis::clipping::cut_elements_to_outline(
									cached.elements, world_bounds);
						}
						cached.alignment_area = std::move(rotated_area);
						// The rail halo is centred on the same source frame as the map,
						// rather than being independently rotated around its own centre.
						if (cached.native_rail_bounds) {
							auto &rail = *cached.native_rail_bounds;
							const double cx = cached.rotation_mask->cx;
							const double cz = cached.rotation_mask->cz;
							double min_x = std::numeric_limits<double>::infinity();
							double min_z = min_x;
							double max_x = -min_x, max_z = -min_x;
							for (const auto &[x, z] : std::array<std::pair<int, int>, 4>{
										 {{rail.min_x(), rail.min_z()},
												 {rail.min_x(), rail.max_z()},
												 {rail.max_x(), rail.min_z()},
												 {rail.max_x(), rail.max_z()}}}) {
								const double dx = x - cx, dz = z - cz;
								const double rx = dx * std::cos(radians) +
												  dz * std::sin(radians) + cx;
								const double rz = -dx * std::sin(radians) +
												  dz * std::cos(radians) + cz;
								min_x = std::min(min_x, rx);
								min_z = std::min(min_z, rz);
								max_x = std::max(max_x, rx);
								max_z = std::max(max_z, rz);
							}
							const auto safe = [](double value) {
								return static_cast<std::int32_t>(std::clamp(value,
										double(std::numeric_limits<std::int32_t>::min()),
										double(std::numeric_limits<
												std::int32_t>::max())));
							};
							rail = XZBBox(safe(std::floor(min_x)),
									safe(std::floor(min_z)), safe(std::ceil(max_x)),
									safe(std::ceil(max_z)));
						}
					}
				}
				cached.element_bounds.clear();
				cached.element_bounds.reserve(cached.elements.size());
				for (const auto &element : cached.elements)
					cached.element_bounds.push_back(
							earth_osmium_detail::earth_element_bounds(element));
			});

			mg->cacheAuthoredMaxY(cached.authored_max_y);
			if (mg->node_min.Y > cached.authored_max_y)
				return;
			if (cached.elements.empty() && !cached.skip_osm)
				return;

			std::shared_ptr<earth_osmium_detail::CachedArnisChunk> chunk;
			{
				std::lock_guard<std::mutex> lock(cached.chunks_mutex);
				const auto found = cached.chunks.find(key);
				if (found != cached.chunks.end()) {
					chunk = found->second;
				} else {
					// Keep a small set of vertically reusable chunk views. In-flight
					// chunks remain alive through their shared_ptr even if evicted.
					if (cached.chunks.size() >= 4)
						cached.chunks.erase(cached.chunks.begin());
					chunk = std::make_shared<earth_osmium_detail::CachedArnisChunk>();
					cached.chunks.emplace(key, chunk);
				}
			}

			// Resolve native rail availability before caching chunk source geometry.
			arnis::init(mg);
			generation_stage = "chunk element selection";
			std::call_once(chunk->elements_once, [&]() {
				constexpr int extra = MAP_BLOCKSIZE * 2;
				const auto args = earth_osmium_detail::earth_arnis_args();
				// Keep complete mapped geometry for either model provider. The
				// placement anchor and raw footprint must not shift when a feature
				// crosses chunk boundaries; 3DMR models can extend farther than the
				// Wikidata voxelizer's maximum footprint.
				const double model_halo =
						std::max(static_cast<double>(
										 arnis::models_3d::wikidata::MAX_XZ_EXTENT_M),
								arnis::models_3d::three_dmr::ASSUMED_HALF_EXTENT_M) *
						args.scale;
				const XZBBox context_bbox(mg->node_min.X - extra, mg->node_min.Z - extra,
						mg->node_max.X + extra, mg->node_max.Z + extra);
				// Native routing can detour up to 48 nodes from source geometry.
				const XZBBox rail_context_bbox(mg->node_min.X - 64, mg->node_min.Z - 64,
						mg->node_max.X + 64, mg->node_max.Z + 64);
				for (std::size_t i = 0; i < cached.elements.size(); ++i) {
					// Select routed tracks even when only their detour enters this chunk.
					const auto &source = cached.elements[i];
					const auto &tags = source.tags();
					const auto wikidata = tags.find("wikidata");
					bool indexed_wikidata = false;
					if (wikidata != tags.end()) {
						const std::string_view value(wikidata->second);
						const auto [begin, end] =
								arnis::unicode_text::trim_whitespace(value);
						indexed_wikidata = arnis::models_3d::lookup_wikidata(
								std::string(value.substr(begin, end - begin)));
					}
					const bool model =
							args.use_3d && (tags.contains("3dmr") || indexed_wikidata);
					const auto &bounds = cached.element_bounds[i];
					const bool model_intersects =
							model && bounds.valid &&
							double(bounds.max_x) >= double(mg->node_min.X) - model_halo &&
							double(bounds.min_x) <= double(mg->node_max.X) + model_halo &&
							double(bounds.max_z) >= double(mg->node_min.Z) - model_halo &&
							double(bounds.min_z) <= double(mg->node_max.Z) + model_halo;
					// Model anchors and dimensions must use the same complete geometry
					// in every chunk, including chunks touched only by the model.
					if (model_intersects) {
						chunk->elements.push_back(source);
						continue;
					}
					const bool native_rail = arnis::railways::advtrains::available() &&
											 source.is_way() &&
											 source.as_way().tags.contains("railway");
					if (!earth_osmium_detail::earth_bounds_intersect(
								cached.element_bounds[i],
								native_rail ? rail_context_bbox : context_bbox))
						continue;
					if (source.is_way()) {
						const auto &source_way = source.as_way();
						// Keep original native railway endpoints and shared OSM nodes.
						if (native_rail) {
							chunk->elements.push_back(source);
							continue;
						}
						arnis::ProcessedWay clipped_way;
						clipped_way.id = source_way.id;
						clipped_way.tags = source_way.tags;
						clipped_way.source_node_refs = source_way.source_node_refs;
						const bool aerialway_with_distinct_ends =
								source_way.tags.contains("aerialway") &&
								source_way.nodes.size() >= 2 &&
								source_way.nodes.front().id != source_way.nodes.back().id;
						const std::array<std::pair<int, int>, 2> original_ends =
								aerialway_with_distinct_ends
										? std::array<std::pair<int, int>,
												  2>{{{source_way.nodes.front().x,
															  source_way.nodes.front().z},
												  {source_way.nodes.back().x,
														  source_way.nodes.back().z}}}
										: std::array<std::pair<int, int>, 2>{};
						clipped_way.nodes = arnis::clipping::clip_way_to_bbox(
								source_way.nodes, context_bbox);
						if (clipped_way.nodes.empty())
							continue;
						if (aerialway_with_distinct_ends)
							arnis::clipping::mark_cut_ends(
									clipped_way.nodes, original_ends, source_way.id);
						chunk->elements.emplace_back(std::move(clipped_way));
					} else if (source.is_relation()) {
						auto relation = source.as_relation();
						const auto &tags = relation.tags;
						// Like Rust parsing, water and building multipolygons must keep
						// their source arcs until the renderer joins them into rings.
						const bool keep_unclipped =
								tags.contains("water") ||
								tags.get("natural") == "water" ||
								tags.get("natural") == "bay" ||
								tags.get("waterway") == "dock" ||
								((tags.contains("building") ||
										 tags.contains("building:part")) &&
										tags.get("type") == "multipolygon");
						if (!keep_unclipped) {
							std::vector<arnis::ProcessedMember> members;
							members.reserve(relation.members.size());
							for (const auto &member : relation.members) {
								auto nodes = arnis::clipping::clip_way_to_bbox(
										member.way->nodes, context_bbox);
								if (nodes.empty())
									continue;
								auto way = std::make_shared<arnis::ProcessedWay>(
										*member.way);
								way->nodes = std::move(nodes);
								members.emplace_back(std::move(way), member.role);
							}
							relation.members = std::move(members);
						}
						if (!relation.members.empty())
							chunk->elements.emplace_back(std::move(relation));
					} else {
						chunk->elements.push_back(source);
					}
				}
			});
			if (chunk->elements.empty() && !cached.skip_osm)
				return;

			generation_stage = "chunk flood-fill preparation";
			std::call_once(chunk->flood_once, [&]() {
				auto args = earth_osmium_detail::earth_arnis_args();
				auto flood =
						arnis::FloodFillCache::precompute(chunk->elements, args.timeout);
				flood.retain_entries();
				chunk->flood_fill_cache =
						std::make_unique<arnis::FloodFillCache>(std::move(flood));
			});

			// The parsed tile stays shared, but expensive dispatch/fill preparation
			// uses only this chunk's spatial view plus the original two-mapblock halo.
			earth_osmium_detail::FloodWaveGuard flood_wave(*chunk);
			generation_stage = "chunk building-footprint preparation";
			std::call_once(chunk->footprints_once, [&]() {
				XZBBox xzbbox(
						mg->node_min.X, mg->node_min.Z, mg->node_max.X, mg->node_max.Z);
				chunk->building_footprints =
						std::make_shared<arnis::BuildingFootprintBitmap>(
								chunk->flood_fill_cache->collect_building_footprints(
										chunk->elements, xzbbox));
			});
			generation_stage = "Arnis world generation";
			earth_osmium_detail::generate_cached_arnis(mg, cached, *chunk);
		} catch (const std::exception &ex) {
			errorstream << "Earth exception during " << generation_stage << ": "
						<< ex.what() << "\n";
		}
	}
};

namespace earth_osmium_detail
{

std::shared_ptr<handler_i> make_handler(
		MapgenEarth *mg, const std::string &path, const std::string &bbox)
{
	return std::make_shared<hdl>(mg, path, bbox);
}

} // namespace earth_osmium_detail
