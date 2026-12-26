#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <osmium/osm/location.hpp>

#include "arnis_ground.h"
#include "arnis_block.h"
#include "arnis-cpp/src/fm_xz_bbox_shape.h"
#include "arnis_projection_frame.h"
#include "arnis-cpp/src/args.h"
#include "arnis-cpp/src/bedrock_addon.h"
#include "arnis-cpp/src/fm_drawn_columns.h"
#include "arnis-cpp/src/water_probe.h"
#include "arnis-cpp/src/fm_garden_land.h"
#include "arnis-cpp/src/decals/registry.h"
#include "arnis-cpp/src/trees/tree_library.h"
#include "mapgen/earth/arnis_projection_frame.h"

#ifdef stoi
#undef stoi
#endif
#ifdef stof
#undef stof
#endif

namespace arnis::stations
{
class SparseCells;
class TrackBedIndex;
class TunnelPinIndex;
}

namespace arnis::structures::playground
{
class Clutter;
}

namespace arnis
{
class CoordinateBitmap;
class XZBBoxShape;

namespace signage
{
struct SignageContext;
}

namespace highways
{
class SignalIndex;
namespace cars
{
class CarNetwork;
}
}

namespace trains
{
class TrainRouteNetwork;
}

// fm: Shared native rail geometry must survive chunk clipping and tile workers.
namespace railways::advtrains
{
struct RailNetwork;
}
// ===

namespace fuel_stations
{
class FuelIndex;
}

namespace element_processing::kerb_strips
{
class KerbStrips;
}

namespace water_depth
{
class BigWaterField;
}

namespace trees::mapped
{
class MappedTrunks;
}
namespace trees
{
struct MappedRequest;
enum class Habitat;
}

namespace block_definitions
{
extern Block CHEST;
extern Block BARREL;
extern Block LIGHT_GRAY_WALL_BANNER;
extern Block WATER;
extern Block SIGN;
extern Block STEEL_SIGN;
extern Block TEXT_SIGN_SMALL;
extern Block TEXT_SIGN_MEDIUM;
extern Block TEXT_SIGN_LARGE;
extern Block DECAL_FRAME;
extern Block EARTH_BENCH;
extern Block EARTH_TRASH_CAN;
extern Block EARTH_STREET_LAMP;
extern Block EARTH_WELL;
extern Block EARTH_BARBECUE;
extern Block EARTH_GRATING;
extern Block EARTH_FENCE_CHAINLINK;
extern Block EARTH_FENCE_BARBED;
extern Block EARTH_FENCE_PICKET;
extern Block EARTH_FENCE_WROUGHT;
extern Block ADV_RAIL_NORTH_SOUTH;
extern Block ADV_RAIL_EAST_WEST;
extern Block ADV_RAIL_DIAGONAL_NE_SW;
extern Block ADV_RAIL_DIAGONAL_NW_SE;
extern Block ADV_RAIL_STRAIGHT_0;
extern Block ADV_RAIL_STRAIGHT_30;
extern Block ADV_RAIL_STRAIGHT_45;
extern Block ADV_RAIL_STRAIGHT_60;
extern Block ADV_RAIL_CURVE_0;
extern Block ADV_RAIL_CURVE_30;
extern Block ADV_RAIL_CURVE_45;
extern Block ADV_RAIL_CURVE_60;
extern Block ADV_RAIL_SLOPE_UP;
extern Block ADV_RAIL_SLOPE_DOWN;
extern bool ADVTRAINS_SLOPES_AVAILABLE;
extern bool ADVTRAINS_AVAILABLE;
extern Block ADV_PLATFORM_HIGH;
}

namespace world_editor
{
using RailHeightKey = std::tuple<std::uint64_t, int, int>;
using RailHeightMap = std::map<RailHeightKey, int>;
}

namespace element_processing::pistes
{
class PisteIndex;
enum class Ground : std::uint8_t;
}

namespace world_editor
{

// A “WorldEditor” that can set blocks in your map
struct WorldEditor
{
	// Java generations with the moving-vehicle extras draw parked cars with the
	// same native display geometry, instead of stamping static car schematics.
	bool parked_car_models = false;
	std::shared_ptr<const highways::SignalIndex> traffic_signal_index;
	std::shared_ptr<const highways::cars::CarNetwork> car_network;
	// Backend-neutral train routes and schedules, shared with tile workers for
	// consumers that animate or otherwise interpret generated rail services.
	std::shared_ptr<const trains::TrainRouteNetwork> train_network;
	// Door/entrance nodes removed with landmark-replaced buildings; shared with tile workers.
	std::shared_ptr<const std::unordered_set<std::uint64_t>> replaced_doors;
	// Bedrock vehicle behavior/resource-pack descriptors. The host owns how to
	// persist or interpret these files; the generator does not write an archive.
	std::shared_ptr<const bedrock_addon::Addon> bedrock_vehicle_payload;
	// fm: Full-source native topology and grades, immutable during generation.
	std::shared_ptr<const railways::advtrains::RailNetwork> native_rail_network;
	std::set<std::uint64_t> native_generated_rails;
	// ===
	// Actual rail-node elevations keyed by OSM way and world XZ. The shared
	// storage is written by parallel tile editors and read after generation.
	std::shared_ptr<RailHeightMap> rail_heights;
	std::shared_ptr<std::mutex> rail_heights_mutex;
	// Shared water/footing samples for ship and pedestrian plans. Probes are filled
	// only after the corresponding world regions have completed their final terrain pass.
	std::shared_ptr<water_probe::WaterProbe> water_probe;
	std::shared_ptr<water_probe::WalkProbe> walk_probe;
	// Surface rails whose overhead foliage gauge is cleared after ground decoration.
	// Tile workers keep independent lists; the merged editor handles sequential passes.
	std::shared_ptr<std::vector<std::tuple<int, int, int>>> laid_rails =
			std::make_shared<std::vector<std::tuple<int, int, int>>>();
	std::shared_ptr<std::mutex> laid_rails_mutex = std::make_shared<std::mutex>();
	std::shared_ptr<const CoordinateBitmap> sealed_surface;
	std::shared_ptr<const CoordinateBitmap> water_areas;
	std::shared_ptr<const GardenLand> garden_land;
	std::shared_ptr<GroundMarks> ground_marks;
	// Landmark-replaced buildings run through the classifier to retain coarse
	// ground marks without writing their ordinary building blocks.
	bool ground_marks_only{false};
	std::shared_ptr<const CoordinateBitmap> carriageway;
	std::shared_ptr<const CoordinateBitmap> sunk_streets;
	std::shared_ptr<const CoordinateBitmap> wall_footprints;
	std::shared_ptr<const CoordinateBitmap> squares;
	std::shared_ptr<const CoordinateBitmap> walks_by_sunk;
	std::shared_ptr<const CoordinateBitmap> drives_by_sunk;
	// Ramp slabs that replaced a road surface still count as road to adjacent curb logic.
	std::unordered_map<std::uint64_t, int> slabbed_road_tops;
	// Crossing footprints are accumulated by parallel highway tile workers and
	// consulted later by the ground pass when adding sidewalk kerb slabs.
	std::shared_ptr<std::set<std::pair<int, int>>> walk_crossings =
			std::make_shared<std::set<std::pair<int, int>>>();
	std::shared_ptr<std::mutex> walk_crossings_mutex = std::make_shared<std::mutex>();
	std::shared_ptr<const CoordinateBitmap> mapped_paths;
	// Keep mapped sidewalks separate from a road only when each tile can see the
	// complete sidewalk run; One World pieces must keep a seam-stable width.
	bool narrow_to_paths = true;
	// Surveyed paved/bare ground under at-grade tracks is ballast, not terrain.
	std::shared_ptr<const CoordinateBitmap> rail_bed;
	std::shared_ptr<const element_processing::kerb_strips::KerbStrips> kerb_strips;
	std::shared_ptr<const CoordinateBitmap> clear_corridors;
	std::shared_ptr<const element_processing::pistes::PisteIndex> piste_index;
	// OSM water and a margin kept clear by survey-derived trees.
	std::shared_ptr<const CoordinateBitmap> tree_keep_clear;
	// Columns occupied by landmark/building-entry drawings. Vegetation and other
	// decorative passes keep these columns clear, including tile-worker halos.
	std::shared_ptr<const fm::DrawnColumns> drawn_columns;
	// Building relief is blocked from street clearance while a building is emitted.
	bool relief_guard{false};
	std::shared_ptr<const stations::SparseCells> station_tree_clearance;
	std::shared_ptr<const stations::TrackBedIndex> station_track_beds;
	std::shared_ptr<const stations::TunnelPinIndex> station_tunnel_pins;
	std::shared_ptr<const fuel_stations::FuelIndex> fuel_index;
	std::shared_ptr<const structures::playground::Clutter> playground_clutter;
	void enable_rail_height_collection()
	{
		rail_heights = std::make_shared<RailHeightMap>();
		rail_heights_mutex = std::make_shared<std::mutex>();
	}
	void set_water_probe(std::shared_ptr<water_probe::WaterProbe> probe)
	{
		water_probe = std::move(probe);
	}
	void set_walk_probe(std::shared_ptr<water_probe::WalkProbe> probe)
	{
		walk_probe = std::move(probe);
	}
	void set_replaced_doors(
			std::shared_ptr<const std::unordered_set<std::uint64_t>> doors)
	{
		replaced_doors = std::move(doors);
	}
	bool door_replaced(std::uint64_t node_id) const
	{
		return replaced_doors && replaced_doors->contains(node_id);
	}
	/// Read planned samples from the completed voxel world while it remains resident.
	void probe_resident();
	void register_rail(std::uint64_t way, int x, int z, int y) const
	{
		// Track all rails inside the generation rectangle for foliage-gauge cleanup;
		// the per-way buried-rail height map below remains tile-owner-only.
		if (in_bounds(x, z) && laid_rails && laid_rails_mutex) {
			std::lock_guard<std::mutex> lock(*laid_rails_mutex);
			laid_rails->emplace_back(x, z, y);
		}
		register_buried_rail(way, x, z, y);
	}
	void register_buried_rail(std::uint64_t way, int x, int z, int y) const
	{
		if (!owns(x, z) || !rail_heights || !rail_heights_mutex)
			return;
		std::lock_guard<std::mutex> lock(*rail_heights_mutex);
		rail_heights->insert_or_assign(RailHeightKey{way, x, z}, y);
	}
	std::vector<std::tuple<int, int, int>> take_laid_rails()
	{
		if (!laid_rails || !laid_rails_mutex)
			return {};
		std::lock_guard<std::mutex> lock(*laid_rails_mutex);
		std::vector<std::tuple<int, int, int>> rails;
		rails.swap(*laid_rails);
		return rails;
	}
	std::optional<int> rail_height(std::uint64_t way, int x, int z) const
	{
		if (!rail_heights || !rail_heights_mutex)
			return std::nullopt;
		std::lock_guard<std::mutex> lock(*rail_heights_mutex);
		const auto it = rail_heights->find(RailHeightKey{way, x, z});
		return it == rail_heights->end() ? std::nullopt : std::optional<int>(it->second);
	}
	RailHeightMap rail_height_snapshot() const
	{
		if (!rail_heights || !rail_heights_mutex)
			return {};
		std::lock_guard<std::mutex> lock(*rail_heights_mutex);
		return *rail_heights;
	}
	void set_sealed_surface(std::shared_ptr<const CoordinateBitmap> mask)
	{
		sealed_surface = std::move(mask);
	}
	void set_garden_land(std::shared_ptr<const GardenLand> land)
	{
		garden_land = std::move(land);
	}
	void mark_ground(GroundMark kind, int x, int z)
	{
		if (ground_marks)
			ground_marks->set(kind, x, z);
	}
	void set_ground_marks_only(bool on) { ground_marks_only = on; }
	bool is_ground_marks_only() const { return ground_marks_only; }
	void init_ground_marks(const XZBBox &bbox)
	{
		ground_marks = std::make_shared<GroundMarks>(bbox);
	}
	bool ground_mark(GroundMark kind, int x, int z) const
	{
		return ground_marks && ground_marks->contains(kind, x, z);
	}
	bool is_lawn(int x, int z) const
	{
		return ground_mark(GroundMark::Lawn, x, z) &&
			   !ground_mark(GroundMark::Wild, x, z);
	}
	void set_carriageway(std::shared_ptr<const CoordinateBitmap> mask)
	{
		carriageway = std::move(mask);
	}
	void set_sunk_streets(std::shared_ptr<const CoordinateBitmap> mask)
	{
		sunk_streets = std::move(mask);
	}
	void mark_slabbed_road_top(int x, int y, int z)
	{
		const auto key = (std::uint64_t(static_cast<std::uint32_t>(x)) << 32) |
						 static_cast<std::uint32_t>(z);
		slabbed_road_tops.insert_or_assign(key, y);
	}
	bool was_road_top(int x, int y, int z) const
	{
		const auto key = (std::uint64_t(static_cast<std::uint32_t>(x)) << 32) |
						 static_cast<std::uint32_t>(z);
		const auto it = slabbed_road_tops.find(key);
		return it != slabbed_road_tops.end() && it->second == y;
	}
	void set_wall_footprints(std::shared_ptr<const CoordinateBitmap> mask)
	{
		wall_footprints = std::move(mask);
	}
	bool on_wall_footprint(int x, int z) const;
	void set_squares(std::shared_ptr<const CoordinateBitmap> mask)
	{
		squares = std::move(mask);
	}
	bool in_square(int x, int z) const;
	void set_walks_by_sunk(std::shared_ptr<const CoordinateBitmap> mask)
	{
		walks_by_sunk = std::move(mask);
	}
	void set_drives_by_sunk(std::shared_ptr<const CoordinateBitmap> mask)
	{
		drives_by_sunk = std::move(mask);
	}
	bool walks_by_sunk_at(int x, int z) const;
	bool drives_by_sunk_at(int x, int z) const;
	void mark_crossing(int x, int z);
	bool near_crossing(int x, int z) const;
	bool on_sunk_street(int x, int z) const;
	bool lowers_streets() const { return static_cast<bool>(sunk_streets); }
	void set_mapped_paths(std::shared_ptr<const CoordinateBitmap> mask)
	{
		mapped_paths = std::move(mask);
	}
	void set_narrow_to_paths(bool narrow) { narrow_to_paths = narrow; }
	bool narrows_to_paths() const { return narrow_to_paths; }
	void set_water_areas(std::shared_ptr<const CoordinateBitmap> mask)
	{
		water_areas = std::move(mask);
	}
	void set_rail_bed(std::shared_ptr<const CoordinateBitmap> mask)
	{
		rail_bed = std::move(mask);
	}
	bool on_rail_bed(int x, int z) const;
	void set_kerb_strips(
			std::shared_ptr<const element_processing::kerb_strips::KerbStrips> strips)
	{
		kerb_strips = std::move(strips);
	}
	void release_kerb_strips() { kerb_strips.reset(); }
	void release_carriageway() { carriageway.reset(); }
	void set_clear_corridors(std::shared_ptr<const CoordinateBitmap> mask)
	{
		clear_corridors = std::move(mask);
	}
	void set_pistes(std::shared_ptr<const element_processing::pistes::PisteIndex> index);
	bool in_piste_aisle(int x, int z) const;
	std::optional<element_processing::pistes::Ground> piste_ground(int x, int z) const;
	void set_tree_keep_clear(std::shared_ptr<const CoordinateBitmap> mask);
	bool tree_keep_clear_any(int x, int z, int radius = 0) const;
	void set_drawn(std::shared_ptr<const fm::DrawnColumns> mask)
	{
		drawn_columns = std::move(mask);
	}
	bool in_drawn(int x, int z) const;
	void set_station_tree_clearance(std::shared_ptr<const stations::SparseCells> mask)
	{
		station_tree_clearance = std::move(mask);
	}
	void set_station_track_beds(std::shared_ptr<const stations::TrackBedIndex> index)
	{
		station_track_beds = std::move(index);
	}
	std::optional<int> station_track_bed(std::uint64_t way, int x, int z) const;
	bool station_on_platform(int x, int z) const;
	std::optional<std::pair<int, bool>> station_tunnel_pin(
			std::uint64_t way, int x, int z) const;
	std::optional<int> station_tunnel_joint_floor(int x, int z) const;
	void set_fuel_index(std::shared_ptr<const fuel_stations::FuelIndex> index)
	{
		fuel_index = std::move(index);
	}
	void set_playground_clutter(
			std::shared_ptr<const structures::playground::Clutter> clutter)
	{
		playground_clutter = std::move(clutter);
	}
	bool in_clear_corridor(int x, int z) const;
	void release_sealed_surface()
	{
		sealed_surface.reset();
		sunk_streets.reset();
		slabbed_road_tops.clear();
		wall_footprints.reset();
		squares.reset();
		walks_by_sunk.reset();
		drives_by_sunk.reset();
		walk_crossings.reset();
		walk_crossings_mutex.reset();
		water_areas.reset();
		mapped_paths.reset();
		garden_land.reset();
		ground_marks.reset();
		clear_corridors.reset();
		piste_index.reset();
		rail_bed.reset();
		station_tree_clearance.reset();
		station_track_beds.reset();
		station_tunnel_pins.reset();
		fuel_index.reset();
		mapped_trunks.reset();
	}
	bool under_mapped_crown(int x, int z) const;
	bool knows_sealed_surface() const;
	bool surface_is_sealed(int x, int z) const;
	bool on_carriageway(int x, int z) const;
	void set_relief_guard(bool on) { relief_guard = on; }
	bool on_mapped_path(int x, int z) const;
	bool green_at(int x, int z) const;
	bool keeps_its_ground(int x, int z, const std::function<bool(int, int)> &paved) const;
	bool keeps_a_pit(int x, int z, const std::function<bool(int, int)> &paved) const;
	bool ground_kept(int x, int z, const std::function<bool(int, int)> &paved,
			bool include_green) const;
	bool nested_area_owns(int x, int z) const;
	uint8_t cover_class(int x, int z) const;
	bool near_beach(int x, int z, double reach) const;
	std::optional<ecoregion::Ecoregion> ecoregion(int x, int z) const;
	struct DecalFrame
	{
		int x, y, z;
		std::int8_t facing, rotation;
		int map_id;
		bool glow;
	};
	struct FrameCellHash
	{
		std::size_t operator()(const std::tuple<int, int, int> &p) const noexcept
		{
			const auto &[x, y, z] = p;
			std::size_t seed = std::hash<int>{}(x);
			seed ^= std::hash<int>{}(y) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
			seed ^= std::hash<int>{}(z) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
			return seed;
		}
	};
	struct FacadePanel
	{
		int x{}, y{}, z{};
		std::int8_t facing{};
		std::uint32_t width{}, height{};
		std::vector<std::uint8_t> pixels;
		// Stable item-model name for entity-backed photo facades; empty for
		// backends that consume the sprite through the facade-panel sink.
		std::string item_name;
	};
	struct PlacedBlockEntity
	{
		int x{}, y{}, z{};
		nlohmann::json nbt;
	};
	struct PlacedSchematicEntity
	{
		int x{}, y{}, z{};
		std::vector<std::uint8_t> nbt;
	};
	struct XZCellHash
	{
		std::size_t operator()(const std::pair<int, int> &p) const noexcept
		{
			const auto key = (std::uint64_t(static_cast<std::uint32_t>(p.first)) << 32) |
							 std::uint32_t(p.second);
			return std::hash<std::uint64_t>{}(key);
		}
	};
	// Sparse per-column bitmap for cells winter snow may pass through (for example,
	// aerialway carriers). Heights are kept relative to the first marked cell.
	struct SnowColumnBits
	{
		int min_y{};
		std::vector<std::uint8_t> values;
		void set(int y)
		{
			if (values.empty()) {
				min_y = y;
				values.push_back(1);
			} else if (y < min_y) {
				values.insert(values.begin(), static_cast<std::size_t>(min_y - y), 0);
				min_y = y;
			}
			const auto offset = static_cast<std::size_t>(y - min_y);
			if (offset >= values.size())
				values.resize(offset + 1, 0);
			values[offset] = 1;
		}
		bool get(int y) const
		{
			return !values.empty() && y >= min_y &&
				   static_cast<std::size_t>(y - min_y) < values.size() &&
				   values[static_cast<std::size_t>(y - min_y)] != 0;
		}
		void merge(const SnowColumnBits &other)
		{
			for (std::size_t i = 0; i < other.values.size(); ++i)
				if (other.values[i])
					set(other.min_y + static_cast<int>(i));
		}
	};
	using SnowTransparentColumns =
			std::unordered_map<std::pair<int, int>, SnowColumnBits, XZCellHash>;
	SnowTransparentColumns transparent_to_snow;
	void mark_transparent_to_snow(int x, int y, int z)
	{
		if (owns(x, z))
			transparent_to_snow[{x, z}].set(y);
	}
	bool transparent_to_snow_at(int x, int y, int z) const
	{
		const auto it = transparent_to_snow.find({x, z});
		return it != transparent_to_snow.end() && it->second.get(y);
	}
	void merge_transparent_to_snow(SnowTransparentColumns &&columns);
	void release_transparent_to_snow(int region_x, int region_z);
	void release_transparent_to_snow();
	MapgenEarth *mg{};
	// Optional sparse backend for standalone/library callers and unit tests that
	// exercise generation without a host MapgenEarth/VoxelManipulator.
	using StandaloneBlockMap =
			std::unordered_map<std::tuple<int, int, int>, Block, FrameCellHash>;
	StandaloneBlockMap standalone_blocks;
	bool standalone_storage = false;
	void enable_standalone_storage(bool enabled = true)
	{
		standalone_storage = enabled;
		standalone_blocks.clear();
	}
	// Projection-aware local frame. Flat worlds retain the legacy X/Z behavior.
	ProjectionFrame projection_frame;
	Ground *ground{};
	// Rust Arc equivalent: the shared water-depth raster remains alive in all
	// tile workers until carving and tunnel routing have finished.
	std::shared_ptr<const water_depth::BigWaterField> water_field;
	// Generation-format state shared by the C++ orchestration layer.
	int generation_format = 0; // Java=0, Bedrock=1, Luanti=2
	bool bake_lighting = false;
	bool start_with_map = false;
	bool place_schematics_enabled = true;
	structures::PropSet enabled_props = structures::PropSet::all();
	bool schematic_tree_pack_available = false;
	bool map_decals = true;
	int first_decal_map_id = decals::DecalRegistry::FIRST_ID;
	// Matches trees::RegionSelector::base_spacing() for the default pack; hosts
	// loading a differently scaled schematic pack may override it.
	int tree_slot_spacing_blocks = 5;
	std::function<double(int)> tree_crown_columns;
	std::function<std::optional<bool>(WorldEditor &, int, int, int, std::uint8_t,
			std::optional<trees::Habitat>, bool, bool, bool, bool)>
			regional_tree_placer;
	std::function<std::optional<bool>(
			WorldEditor &, int, int, int, std::uint8_t, const trees::MappedRequest &)>
			mapped_regional_tree_placer;
	// Authored OSM trunks suppress procedural canopy crowns in the same cells,
	// matching Rust's MappedTrunks pass during streamed ground decoration.
	std::shared_ptr<const trees::mapped::MappedTrunks> mapped_trunks;
	std::shared_ptr<const std::vector<std::pair<int, int>>> mapped_cranes;
	GameMode gamemode = GameMode::Creative;
	MobSpawning mob_spawning = MobSpawning::Off;
	std::int64_t world_time = 6000;
	std::string level_name, projection_name;
	std::filesystem::path output_path;
	// Geographic bounds are owned by the mapgen host.  Keeping them with the
	// editor lets renderer-side pipeline ports (tree packs, previews, landmarks)
	// use the same metadata without depending on a Rust-only GenerationOptions.
	double min_lat = 0.0, max_lat = 0.0, min_lon = 0.0, max_lon = 0.0;
	// Stable area anchor used for region-based materials and palettes. Bounds stay
	// local to a chunk for providers and projections; the anchor keeps adjacent
	// chunks of one generation job from choosing different regional styles.
	std::optional<std::pair<double, double>> geographic_anchor_override;
	// Climate and regional palettes use the center of these area bounds, matching
	// the Rust writer for both normal generation and One World extensions.
	bool flush_requested = false, save_requested = false;
	std::function<bool()> flush_sink, save_sink, preview_sink, map_item_sink,
			world_settings_sink;
	std::function<void(const std::string &)> generation_error_sink;
	std::optional<std::uint64_t> active_tile_overlay;
	std::function<std::optional<std::uint64_t>(int, int, int, int)> begin_tile_sink;
	std::function<bool(std::uint64_t)> merge_tile_sink;
	bool tile_hooks_thread_safe = false;
	bool defer_tile_merges = false;
	std::vector<std::uint64_t> deferred_tile_overlays;
	int spawn_x = 0, spawn_y = 0, spawn_z = 0;
	double projection_scale = 1.0;
	// A host that understands Java/Sponge block states can retain schematic
	// properties (facing, axis, slab type, etc.) instead of losing them at the
	// Freeminer Node boundary.  The default mapgen path still writes `block`.
	std::function<void(const BlockWithProperties &, int, int, int)> block_properties_sink;
	std::function<void(
			int, int, int, const std::vector<std::tuple<std::string, int, int>> &)>
			chest_sink;
	// Full Java-style chest item compounds for data components such as map IDs.
	std::function<void(int, int, int, const std::vector<nlohmann::json> &)>
			chest_nbt_sink;
	std::function<void(
			int, int, int, const std::vector<std::tuple<std::string, int, int>> &)>
			barrel_sink;
	// Full Java-style item compounds for backends that preserve item metadata
	// (Slot, damage, display color, and modern item components).
	std::function<void(int, int, int, const std::vector<nlohmann::json> &)>
			barrel_nbt_sink;
	// Block entities are retained when the corresponding backend sink is absent,
	// matching Rust's chunk-owned block_entities collection for library callers.
	std::vector<PlacedBlockEntity> placed_block_entities;
	std::function<void(int, int, int)> bed_sink;
	// Optional backend event for newly generated water/lava source blocks. Java
	// exporters serialize scheduled ticks; live-world hosts may handle flow via
	// their native simulation instead.
	std::function<void(const Block &, pos_t, pos_t, pos_t)> fluid_tick_sink;
	// Raw schematic block-entity payload. When set, the decoder passes payloads
	// through unchanged instead of applying lossy built-in compatibility parsing.
	std::function<bool(std::optional<std::uint64_t>, int, int, int,
			const std::vector<std::uint8_t> &)>
			schem_entity_sink;
	bool schem_entity_sink_thread_safe = false;
	// Original payloads retained when no raw sink is installed. If consuming both
	// this and placed_block_entities, prefer the raw record at matching coords.
	std::vector<PlacedSchematicEntity> placed_schematic_entities;
	std::function<void(int, int, int, const std::string &)> item_frame_sink;
	// Backend-native entity payload. Java-capable consumers can serialize this
	// directly to entity NBT; the mapgen host may leave it unset when entities
	// are not supported by its output format. If absent or if it rejects an
	// entity, the JSON is retained here so library callers can collect the same
	// generated records Rust keeps in its world data.
	std::function<bool(const nlohmann::json &)> entity_sink;
	std::vector<nlohmann::json> placed_entities;
	std::function<void(int, int, int, const std::string &, const std::string &,
			const std::vector<std::pair<std::string, std::string>> &)>
			banner_sink;
	std::shared_ptr<const decals::DecalRegistry> decal_registry;
	// Per-generation signage state.  Rust keeps this in WorldEditor so parallel
	// emerge threads never exchange intersection indexes or regional styles.
	std::shared_ptr<const signage::SignageContext> signage_context;
	std::function<bool(WorldEditor &, const DecalFrame &)> decal_frame_sink;
	bool decal_frame_sink_thread_safe = false;
	// Backend contract for preset facade panels.  The mapgen layer supplies the
	// already-cropped RGB panel; Java/Bedrock/Luanti hosts may encode or place
	// it according to their native entity/texture mechanism.
	std::function<bool(int, int, int, std::int8_t, const std::vector<std::uint8_t> &,
			std::uint32_t, std::uint32_t)>
			facade_panel_sink;
	std::vector<FacadePanel> placed_facade_panels;
	std::unordered_set<std::tuple<int, int, int>, FrameCellHash> frame_cells;
	std::vector<DecalFrame> placed_frames;
	std::unordered_set<std::tuple<int, int, int>, FrameCellHash> active_frame_cells;
	std::vector<DecalFrame> active_placed_frames;
	std::unordered_map<std::pair<int, int>, Block, XZCellHash> support_columns;
	std::unordered_map<std::pair<int, int>, Block, XZCellHash> active_support_columns;
	// Track hedge cells so later area cleanup (for example sports-pitch clearing)
	// does not erase a living boundary that was emitted by the barrier pass.
	std::unordered_set<std::pair<int, int>, XZCellHash> hedge_columns;
	// Track mapped walls, railings and fences so terrain decoration can avoid
	// planting through their footprints after tile results are merged.
	std::unordered_set<std::pair<int, int>, XZCellHash> barrier_columns;
	// Claim each deterministic regional-tree trunk slot once per tile editor, as
	// in Rust, so several ground cells snapping to one schematic do not stamp it twice.
	std::unordered_set<std::pair<int, int>, XZCellHash> claimed_tree_slots;
	// Door thresholds reserve their approach so schematic and procedural tree
	// placement cannot close off an entrance later in the same generation pass.
	std::unordered_set<std::pair<int, int>, XZCellHash> door_ways;
	std::unordered_set<std::pair<int, int>, XZCellHash> stepped_doors;
	// Sparse, tile-local road elevations. Keep these separate from the terrain
	// sample cache so tile results can transfer only their own road surfaces.
	using RoadSurfaceOverrides = std::unordered_map<std::pair<int, int>, int, XZCellHash>;
	// Overrides emitted by the currently open tile are visible to that tile's
	// terrain passes, then transferred to the committed map at ordered merge.
	RoadSurfaceOverrides road_surface_overrides;
	RoadSurfaceOverrides active_road_surface_overrides;
	// Station top levels are computed once before element dispatch and shared
	// with tile workers so rail profiles can query them before station rendering.
	std::shared_ptr<const RoadSurfaceOverrides> station_surface_levels;
	// Lamps are installed before later water passes; retain their columns so
	// quay-edge false positives can be removed once water has been carved.
	std::vector<std::pair<int, int>> lamp_columns;
	// Benches and bins are checked after water carving, then removed if submerged.
	std::vector<std::vector<std::tuple<int, int, int>>> furniture_cells;
	// Bounds of the full generation area. Tile merges keep the owning tile's
	// road elevations and retain non-owned values only outside this area.
	std::optional<std::tuple<int, int, int, int>> generation_bounds;
	std::shared_ptr<const arnis::XZBBoxShape> generation_outline;
	// Rust gives each tile editor its own clipped halo bbox. Keep that distinct
	// from both the full world bounds and strict single-tile ownership bounds.
	std::optional<std::tuple<int, int, int, int>> tile_editor_bounds;
	bool tile_active = false;
	using WrittenCellSet = std::unordered_set<std::tuple<int, int, int>, FrameCellHash>;
	WrittenCellSet written_cells;
	WrittenCellSet tile_merged_written_cells;
	// Preserve generic block states alongside mapgen's MapNode representation so
	// later material-only passes can retain the state at that exact position.
	std::unordered_map<std::tuple<int, int, int>, std::shared_ptr<const BlockProperties>,
			FrameCellHash>
			block_properties_by_cell;
	// Retain non-string fastnbt::Value shapes without forcing them through the
	// block-state string view above.
	std::unordered_map<std::tuple<int, int, int>,
			std::shared_ptr<const BlockWithProperties::PropertyValue>, FrameCellHash>
			nbt_properties_by_cell;
	// Retain only the block-state bit needed by winter roof styling. MapNode does
	// not carry generic Java/Sponge properties, so the output callback alone
	// cannot answer whether a generated slab or stair has a full top face.
	WrittenCellSet full_top_state_cells;
	bool tile_scope_active = false;
	// Effective terrain elevation cache. The dense part covers the mapchunk and
	// its OSM halo; unusual out-of-halo queries use the sparse fallback. Road
	// surface overrides are kept separately above and take precedence.
	struct GroundLevelCache
	{
		std::unique_ptr<std::atomic<int>[]> dense;
		std::size_t dense_size = 0;
		mutable std::mutex overflow_mutex;
		std::unordered_map<std::pair<int, int>, int, XZCellHash> overflow;
	};
	// Tile workers share immutable terrain samples and publish lazy cache entries
	// atomically, matching Rust's Arc-backed Ground and avoiding a dense-cache copy
	// per independent tile editor.
	std::shared_ptr<GroundLevelCache> ground_level_cache =
			std::make_shared<GroundLevelCache>();
	int ground_cache_min_x = 0, ground_cache_min_z = 0;
	std::size_t ground_cache_width = 0, ground_cache_height = 0;
	std::optional<std::tuple<int, int, int, int>> strict_bounds;
	// Piece ownership is wider in scope than a streamed tile's strict bounds:
	// pieces may plan with halos but only write inside their leased rectangle.
	std::optional<std::tuple<int, int, int, int>> write_bounds;
	int ground_origin_x = 0, ground_origin_z = 0;
	bool ground_origin_set = false;
	void set_generation_format(int f) { generation_format = f; }
	int get_generation_format() const { return generation_format; }
	int format() const { return generation_format; }
	void set_bake_lighting(bool v) { bake_lighting = v; }
	void set_place_schematics(bool v) { place_schematics_enabled = v; }
	bool place_schematics() const { return place_schematics_enabled; }
	void set_props(structures::PropSet props) { enabled_props = props; }
	bool place_prop(structures::Prop prop) const { return enabled_props.has(prop); }
	void set_tree_slot_spacing(int spacing)
	{
		tree_slot_spacing_blocks = std::max(1, spacing);
	}
	void set_schematic_tree_pack_available(bool available)
	{
		schematic_tree_pack_available = available;
	}
	bool has_schematic_tree_pack() const { return schematic_tree_pack_available; }
	int get_tree_slot_spacing() const { return tree_slot_spacing_blocks; }
	int tree_slot_spacing() const { return tree_slot_spacing_blocks; }
	void set_ground_origin(int x, int z);
	void reserve_ground_level_cache();
	XZPoint ground_point(int x, int z) const;
	void set_regional_tree_placer(
			std::function<std::optional<bool>(WorldEditor &, int, int, int, std::uint8_t,
					std::optional<trees::Habitat>, bool, bool, bool, bool)>
					placer,
			bool thread_safe = false)
	{
		regional_tree_placer = std::move(placer);
		regional_tree_placer_thread_safe = thread_safe;
	}
	bool regional_tree_placer_thread_safe = false;
	std::optional<bool> place_regional_tree(int x, int y, int z, std::uint8_t cover,
			std::optional<trees::Habitat> habitat_hint = std::nullopt,
			bool tagged = false, bool wet_ground = false, bool allow_on_paved = false,
			bool density_decided = false)
	{
		if (!regional_tree_placer)
			return std::nullopt;
		return regional_tree_placer(*this, x, y, z, cover, habitat_hint, tagged,
				wet_ground, allow_on_paved, density_decided);
	}
	void set_mapped_regional_tree_placer(
			decltype(mapped_regional_tree_placer) placer, bool thread_safe = false)
	{
		mapped_regional_tree_placer = std::move(placer);
		mapped_regional_tree_placer_thread_safe = thread_safe;
	}
	bool mapped_regional_tree_placer_thread_safe = false;
	std::optional<bool> place_mapped_regional_tree(
			int x, int y, int z, std::uint8_t cover, const trees::MappedRequest &request)
	{
		if (!mapped_regional_tree_placer)
			return std::nullopt;
		return mapped_regional_tree_placer(*this, x, y, z, cover, request);
	}
	void set_start_with_map(bool v) { start_with_map = v; }
	void set_map_decals(bool v) { map_decals = v; }
	bool map_decals_enabled() const { return map_decals; }
	void set_first_decal_map_id(int id) { first_decal_map_id = id; }
	void set_decal_registry(std::shared_ptr<const decals::DecalRegistry> registry)
	{
		decal_registry = std::move(registry);
	}
	void set_signage_context(std::shared_ptr<const signage::SignageContext> context)
	{
		signage_context = std::move(context);
	}
	std::shared_ptr<const signage::SignageContext> take_signage_context()
	{
		auto context = std::move(signage_context);
		signage_context.reset();
		return context;
	}
	void set_decal_frame_sink(std::function<bool(WorldEditor &, const DecalFrame &)> sink,
			bool thread_safe = false)
	{
		decal_frame_sink = std::move(sink);
		decal_frame_sink_thread_safe = thread_safe;
	}
	void set_facade_panel_sink(std::function<bool(int, int, int, std::int8_t,
					const std::vector<std::uint8_t> &, std::uint32_t, std::uint32_t)>
					sink)
	{
		facade_panel_sink = std::move(sink);
	}
	bool place_facade_panel(int x, int y, int z, std::int8_t facing,
			std::vector<std::uint8_t> pixels, std::uint32_t width, std::uint32_t height);
	void clear_facade_panels() { placed_facade_panels.clear(); }
	const std::vector<FacadePanel> &facade_panels() const { return placed_facade_panels; }
	std::vector<FacadePanel> take_facade_panels()
	{
		return std::exchange(placed_facade_panels, {});
	}
	void record_facade_panel(int x, int y, int z, std::int8_t facing,
			std::vector<std::uint8_t> pixels, std::uint32_t width, std::uint32_t height,
			const std::string &item_name = {});
	void set_chest_sink(std::function<void(int, int, int,
					const std::vector<std::tuple<std::string, int, int>> &)>
					sink)
	{
		chest_sink = std::move(sink);
	}
	void set_chest_nbt_sink(
			std::function<void(int, int, int, const std::vector<nlohmann::json> &)> sink)
	{
		chest_nbt_sink = std::move(sink);
	}
	void set_chest_with_items_absolute(int x, int y, int z,
			const std::vector<std::tuple<std::string, int, int>> &items);
	void set_chest_with_nbt_items_absolute(
			int x, int y, int z, const std::vector<nlohmann::json> &items);
	// Rust-compatible Java map/branding display built from backend-neutral world records.
	void place_map_item_frame(int spawn_x, int spawn_z, int map_id, int branding_map_id);
	void place_branding_map_only(int spawn_x, int spawn_z, int branding_map_id);
	void set_barrel_sink(std::function<void(int, int, int,
					const std::vector<std::tuple<std::string, int, int>> &)>
					sink)
	{
		barrel_sink = std::move(sink);
	}
	void set_barrel_nbt_sink(
			std::function<void(int, int, int, const std::vector<nlohmann::json> &)> sink)
	{
		barrel_nbt_sink = std::move(sink);
	}
	void set_barrel_with_items_absolute(int x, int y, int z,
			const std::vector<std::tuple<std::string, int, int>> &items);
	void set_barrel_with_nbt_items_absolute(
			int x, int y, int z, const std::vector<nlohmann::json> &items);
	void set_bed_sink(std::function<void(int, int, int)> sink)
	{
		bed_sink = std::move(sink);
	}
	void set_fluid_tick_sink(std::function<void(const Block &, pos_t, pos_t, pos_t)> sink)
	{
		fluid_tick_sink = std::move(sink);
	}
	void schedule_fluid_tick(const Block &fluid, pos_t x, pos_t y, pos_t z)
	{
		if ((fluid == block_definitions::WATER || fluid == block_definitions::LAVA) &&
				fluid_tick_sink)
			fluid_tick_sink(fluid, x, y, z);
	}
	void set_schem_entity_sink(std::function<bool(std::optional<std::uint64_t>, int, int,
									   int, const std::vector<std::uint8_t> &)>
									   sink,
			bool thread_safe = false)
	{
		schem_entity_sink = std::move(sink);
		schem_entity_sink_thread_safe = thread_safe;
	}
	void retain_schematic_entity(
			int x, int y, int z, const std::vector<std::uint8_t> &nbt)
	{
		if (!owns(x, z) || !in_bounds(x, z))
			return;
		if (schem_entity_sink && schem_entity_sink(active_tile_overlay, x, y, z, nbt))
			return;
		placed_schematic_entities.push_back({x, y, z, nbt});
	}
	const std::vector<PlacedSchematicEntity> &get_placed_schematic_entities() const
	{
		return placed_schematic_entities;
	}
	void set_item_frame_sink(std::function<void(int, int, int, const std::string &)> sink)
	{
		item_frame_sink = std::move(sink);
	}
	void set_entity_sink(std::function<bool(const nlohmann::json &)> sink)
	{
		entity_sink = std::move(sink);
	}
	bool has_entity_sink() const { return static_cast<bool>(entity_sink); }
	bool add_entity(const std::string &id, int x, int y, int z,
			const nlohmann::json &extra = nlohmann::json::object());
	bool add_entity_exact(const std::string &id, double x, double absolute_y, double z,
			std::int64_t seed, nlohmann::json extra);
	bool add_item_display(double x, double absolute_y, double z, std::int64_t seed,
			nlohmann::json extra);
	bool add_block_display(double x, double absolute_y, double z, std::int64_t seed,
			nlohmann::json extra)
	{
		return add_entity_exact(
				"minecraft:block_display", x, absolute_y, z, seed, std::move(extra));
	}
	const std::vector<nlohmann::json> &get_placed_entities() const
	{
		return placed_entities;
	}
	void set_banner_sink(
			std::function<void(int, int, int, const std::string &, const std::string &,
					const std::vector<std::pair<std::string, std::string>> &)>
					sink)
	{
		banner_sink = std::move(sink);
	}
	void set_bed_block_entity_absolute(int x, int y, int z)
	{
		if (!block_exists_absolute(x, y, z) || !owns(x, z) || !in_bounds(x, z))
			return;
		if (bed_sink) {
			bed_sink(x, y, z);
			return;
		}
		placed_block_entities.push_back({x, y, z,
				{{"id", "minecraft:bed"}, {"x", x}, {"y", y}, {"z", z},
						{"keepPacked", 0}}});
	}
	const std::vector<PlacedBlockEntity> &get_placed_block_entities() const
	{
		return placed_block_entities;
	}
	// Inclusive tile ownership bounds. Geometry may write through the tile halo;
	// owns() is reserved for single-owner side effects and undergrowth filtering.
	void set_strict_bounds(int min_x, int min_z, int max_x, int max_z)
	{
		strict_bounds = std::tuple{min_x, min_z, max_x, max_z};
	}
	void clear_strict_bounds() { strict_bounds.reset(); }
	void set_write_bounds(std::optional<std::tuple<int, int, int, int>> bounds)
	{
		write_bounds = std::move(bounds);
	}
	std::optional<std::tuple<int, int, int, int>> get_write_bounds() const
	{
		return write_bounds;
	}
	bool in_write_bounds(int x, int z) const
	{
		if (!write_bounds)
			return true;
		const auto &[min_x, min_z, max_x, max_z] = *write_bounds;
		return x >= min_x && x <= max_x && z >= min_z && z <= max_z;
	}
	bool owns(int x, int z) const;
	// Tile editors use their own clipped halo bbox, matching Rust's editor bounds;
	// otherwise use the full generation rectangle rather than the active mapgen
	// buffer. Ownership remains a separate core-tile test.
	bool in_bounds(int x, int z) const
	{
		if (tile_active && tile_editor_bounds) {
			const auto &[min_x, min_z, max_x, max_z] = *tile_editor_bounds;
			return x >= min_x && x <= max_x && z >= min_z && z <= max_z &&
				   (!generation_outline || generation_outline->contains(x, z));
		}
		if (!generation_bounds)
			return pos_ok(x, z) &&
				   (!generation_outline || generation_outline->contains(x, z));
		const auto &[min_x, min_z, max_x, max_z] = *generation_bounds;
		return x >= min_x && x <= max_x && z >= min_z && z <= max_z &&
			   (!generation_outline || generation_outline->contains(x, z));
	}
	std::tuple<int, int, int, int> bounds() const
	{
		if (tile_active && tile_editor_bounds)
			return *tile_editor_bounds;
		if (generation_bounds)
			return *generation_bounds;
		if (!mg)
			return {0, 0, -1, -1};
		const auto [min_x, min_z] = get_min_coords();
		const auto [max_x, max_z] = get_max_coords();
		return {min_x, min_z, max_x, max_z};
	}
	void register_hedge(int x, int z) { hedge_columns.emplace(x, z); }
	bool is_hedge(int x, int z) const { return hedge_columns.contains({x, z}); }
	void register_barrier(int x, int z) { barrier_columns.emplace(x, z); }
	bool is_barrier(int x, int z) const { return barrier_columns.contains({x, z}); }
	bool claim_tree_slot(int x, int z) { return claimed_tree_slots.emplace(x, z).second; }
	void keep_door_way(int x, int z) { door_ways.emplace(x, z); }
	bool in_door_way(int x, int z) const { return door_ways.contains({x, z}); }
	void step_door_in(int x, int z) { stepped_doors.emplace(x, z); }
	bool door_stepped_in(int x, int z) const { return stepped_doors.contains({x, z}); }
	void keep_door_way_around(int x, int z)
	{
		for (int d = 1; d <= 2; ++d) {
			keep_door_way(x + d, z);
			keep_door_way(x - d, z);
			keep_door_way(x, z + d);
			keep_door_way(x, z - d);
		}
		for (const auto &[dx, dz] :
				std::array<std::pair<int, int>, 4>{{{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}})
			keep_door_way(x + dx, z + dz);
	}
	void keep_door_approach(int x, int z, int nx, int nz, int tx, int tz, int leaves = 0)
	{
		for (int t = -1; t <= std::max(0, leaves); ++t)
			for (int d = 1; d <= 2; ++d)
				keep_door_way(x + nx * d + tx * t, z + nz * d + tz * t);
	}
	bool signage_enabled() const { return map_decals && bool(decal_registry); }
	bool place_sign_node(Block sign, int x, int y, int z, std::int8_t param2,
			const std::string &text = {});
	bool place_text_sign(
			int x, int y, int z, std::int8_t facing, const std::string &text, bool steel);
	static std::tuple<int, int, int> decal_frame_cell(
			int x, int y, int z, std::int8_t facing);
	bool cell_has_frame(int x, int y, int z) const;
	bool place_map_decal_ex(int x, int y, int z, std::int8_t facing, int map_id,
			std::int8_t rotation = 0, bool glow = false, bool require_air = false);
	static std::tuple<int, int, int, int> panel_axes(std::int8_t facing);
	bool place_decal_panel(int x, int y, int z, std::int8_t facing,
			const decals::DecalKey &key, bool glow = false, bool require_hosts = false);
	bool decal_panel_fits(
			int x, int y, int z, std::int8_t facing, const decals::DecalKey &key) const;
	bool place_decal(
			int x, int y, int z, std::int8_t facing, const decals::DecalKey &key);
	static std::pair<int, int> panel_left_anchor(
			int x, int z, std::int8_t facing, int cols);
	static std::int8_t facing_for_normal(int nx, int nz);
	std::vector<DecalFrame> item_frames() const { return placed_frames; }
	void set_game_settings(
			GameMode mode, std::int64_t time, MobSpawning mobs = MobSpawning::Off)
	{
		gamemode = mode;
		world_time = time;
		mob_spawning = mobs;
	}
	void set_level_name(std::string n) { level_name = std::move(n); }
	void set_spawn(int x, int y, int z)
	{
		spawn_x = x;
		spawn_y = y;
		spawn_z = z;
	}
	void set_projection_info(std::string p, double s)
	{
		projection_name = std::move(p);
		projection_scale = s;
	}
	double scale() const { return projection_scale; }
	void set_geographic_bounds(
			double min_lat_, double max_lat_, double min_lon_, double max_lon_)
	{
		min_lat = min_lat_;
		max_lat = max_lat_;
		min_lon = min_lon_;
		max_lon = max_lon_;
	}
	std::array<double, 4> geographic_bounds() const
	{
		return {min_lat, max_lat, min_lon, max_lon};
	}
	void set_geographic_anchor(double lat, double lon)
	{
		geographic_anchor_override = std::pair{lat, lon};
	}
	std::pair<double, double> geo_anchor() const;
	void set_output_path(std::filesystem::path p) { output_path = std::move(p); }
	void set_block_properties_sink(
			std::function<void(const BlockWithProperties &, int, int, int)> sink)
	{
		block_properties_sink = std::move(sink);
	}
	void request_flush() { flush_requested = true; }
	void request_save() { save_requested = true; }
	void set_generation_error_sink(std::function<void(const std::string &)> sink)
	{
		generation_error_sink = std::move(sink);
	}
	void report_generation_error(const std::string &message) const
	{
		if (generation_error_sink)
			generation_error_sink(message);
	}
	void set_persistence_hooks(std::function<bool()> flush, std::function<bool()> save,
			std::function<bool()> preview = {}, std::function<bool()> map_item = {},
			std::function<bool()> world_settings = {})
	{
		flush_sink = std::move(flush);
		save_sink = std::move(save);
		preview_sink = std::move(preview);
		map_item_sink = std::move(map_item);
		world_settings_sink = std::move(world_settings);
	}
	bool finalize_persistence();
	void set_tile_hooks(
			std::function<std::optional<std::uint64_t>(int, int, int, int)> begin_tile,
			std::function<bool(std::uint64_t)> merge_tile, bool thread_safe = false)
	{
		begin_tile_sink = std::move(begin_tile);
		merge_tile_sink = std::move(merge_tile);
		tile_hooks_thread_safe = thread_safe;
	}
	void set_defer_tile_merges(bool defer) { defer_tile_merges = defer; }
	bool flush_deferred_tile_merges()
	{
		bool merged = true;
		if (merge_tile_sink)
			for (const auto id : deferred_tile_overlays)
				merged = merge_tile_sink(id) && merged;
		deferred_tile_overlays.clear();
		return merged;
	}
	bool begin_tile(int min_x, int min_z, int max_x, int max_z)
	{
		tile_active = false;
		active_tile_overlay.reset();
		if (begin_tile_sink) {
			active_tile_overlay = begin_tile_sink(min_x, min_z, max_x, max_z);
			if (!active_tile_overlay)
				return false;
		}
		tile_active = true;
		active_road_surface_overrides.clear();
		if (station_surface_levels)
			for (const auto &[cell, y] : *station_surface_levels) {
				const auto &[x, z] = cell;
				if (in_bounds(x, z))
					active_road_surface_overrides.insert_or_assign(cell, y);
			}
		active_support_columns.clear();
		active_frame_cells.clear();
		active_placed_frames.clear();
		if (!tile_scope_active) {
			tile_merged_written_cells.clear();
			tile_merged_written_cells.insert(written_cells.begin(), written_cells.end());
			tile_scope_active = true;
		}
		written_cells.clear();
		return true;
	}
	void set_generation_bounds(int min_x, int min_z, int max_x, int max_z)
	{
		generation_bounds = std::tuple{min_x, min_z, max_x, max_z};
	}
	void set_generation_outline(std::shared_ptr<const arnis::XZBBoxShape> outline)
	{
		generation_outline = std::move(outline);
	}
	void set_tile_editor_bounds(int min_x, int min_z, int max_x, int max_z)
	{
		tile_editor_bounds = std::tuple{min_x, min_z, max_x, max_z};
	}
	bool merge_tile(int min_x, int min_z, int max_x, int max_z)
	{
		if (merge_tile_sink) {
			if (!active_tile_overlay)
				return false;
			if (defer_tile_merges)
				deferred_tile_overlays.push_back(*active_tile_overlay);
			else if (!merge_tile_sink(*active_tile_overlay))
				return false;
		}
		for (const auto &[coordinate, y] : active_road_surface_overrides) {
			const auto &[x, z] = coordinate;
			const bool owned = x >= min_x && x <= max_x && z >= min_z && z <= max_z;
			const bool outside_world = !generation_bounds || [&] {
				const auto &[world_min_x, world_min_z, world_max_x, world_max_z] =
						*generation_bounds;
				return x < world_min_x || x > world_max_x || z < world_min_z ||
					   z > world_max_z;
			}();
			if (owned || outside_world)
				road_surface_overrides.insert_or_assign(coordinate, y);
		}
		active_road_surface_overrides.clear();
		for (const auto &[coordinate, block] : active_support_columns)
			support_columns.insert_or_assign(coordinate, block);
		active_support_columns.clear();
		frame_cells.insert(active_frame_cells.begin(), active_frame_cells.end());
		placed_frames.insert(placed_frames.end(), active_placed_frames.begin(),
				active_placed_frames.end());
		active_placed_frames.clear();
		active_frame_cells.clear();
		tile_active = false;
		active_tile_overlay.reset();
		if (tile_scope_active) {
			tile_merged_written_cells.insert(written_cells.begin(), written_cells.end());
			written_cells.clear();
		}
		return true;
	}
	WorldEditor make_tile_worker() const;
	bool tile_worker_callbacks_safe() const;
	bool merge_tile_worker(WorldEditor &&worker, int min_x, int min_z, int max_x,
			int max_z,
			const std::set<std::pair<int, int>> *road_surface_regions = nullptr);
	void finish_tile_pass()
	{
		if (!tile_scope_active)
			return;
		tile_merged_written_cells.insert(written_cells.begin(), written_cells.end());
		written_cells.insert(
				tile_merged_written_cells.begin(), tile_merged_written_cells.end());
		tile_merged_written_cells.clear();
		tile_scope_active = false;
	}
	bool flush_requested_now() const { return flush_requested; }
	bool save_requested_now() const { return save_requested; }
	void clear_flush_request() { flush_requested = false; }
	void clear_save_request() { save_requested = false; }
	std::filesystem::path schematic_asset_root;
	std::filesystem::path cave_asset_root;
	void set_schematic_asset_root(std::filesystem::path root)
	{
		schematic_asset_root = std::move(root);
	}
	const std::filesystem::path &get_schematic_asset_root() const
	{
		return schematic_asset_root;
	}
	void set_cave_asset_root(std::filesystem::path root)
	{
		cave_asset_root = std::move(root);
	}
	const std::filesystem::path &get_cave_asset_root() const { return cave_asset_root; }
	Ground *get_ground() const { return ground; }; // may return nullptr

	bool pos_ok(int x, int z) const;
	// Place a block at (x, y, z). The optional adjacency arguments
	// mimic the Rust code’s “Some(&[COBBLESTONE, COBBLESTONE_WALL])” idea.
	void set_block(const Block &block, int x, int y, int z,
			const std::optional<std::vector<Block>> &replace_with = {},
			const std::optional<std::vector<Block>> &avoid = {});

	// Convert a feature-local east/up/north coordinate into engine coordinates.
	// Callers migrating curved placement should use this before absolute writes.
	v3pos_t projection_position(double east, double up, double north) const;

	const v3d &projection_up() const { return projection_frame.up; }

	bool try_set_block_absolute(const Block &block, int x, int y, int z,
			const std::optional<std::vector<Block>> &maybe_variants = {},
			const std::optional<std::vector<Block>> &maybe_replacements = {},
			bool allow_outside_outline = false, bool explicit_clear = false);

	void set_block_absolute(const Block &block, int x, int y, int z,
			const std::optional<std::vector<Block>> &maybe_variants = {},
			const std::optional<std::vector<Block>> &maybe_replacements = {})
	{
		try_set_block_absolute(block, x, y, z, maybe_variants, maybe_replacements);
	}
	void clear_block_absolute(int x, int y, int z)
	{
		try_set_block_absolute(block_definitions::AIR, x, y, z, std::nullopt,
				std::vector<Block>{}, false, true);
	}

	// Place feature-local east/up/north coordinates through the active
	// projection frame. Absolute world writes deliberately remain separate.
	bool try_set_block_local(const Block &block, double east, double up, double north,
			const std::optional<std::vector<Block>> &maybe_variants = {},
			const std::optional<std::vector<Block>> &maybe_replacements = {});

	void set_block_local(const Block &block, double east, double up, double north,
			const std::optional<std::vector<Block>> &maybe_variants = {},
			const std::optional<std::vector<Block>> &maybe_replacements = {})
	{
		try_set_block_local(block, east, up, north, maybe_variants, maybe_replacements);
	}

	void set_block_absolute(const Block &block, int x, int y, int z,
			const std::vector<Block> *variants, const std::vector<Block> *replacements);

	bool try_set_block_with_properties_absolute(const BlockWithProperties &bwp, int32_t x,
			int32_t y, int32_t z, const std::optional<std::vector<Block>> &variants,
			const std::optional<std::vector<Block>> &replacements);

	void set_block_with_properties_absolute(const BlockWithProperties &bwp, int32_t x,
			int32_t y, int32_t z, const std::optional<std::vector<Block>> &variants = {},
			const std::optional<std::vector<Block>> &replacements = {});

	void set_block_with_properties_absolute(const BlockWithProperties &bwp, int32_t x,
			int32_t y, int32_t z, const std::vector<Block> *variants,
			const std::vector<Block> *replacements);
	bool check_for_block(
			int x, int y, int z, const std::optional<std::vector<Block>> &blocks);

	// Rust WorldEditor::block_at: true for a present non-air node.  It is kept
	// separate from check_for_block because callers need an occupancy test,
	// rather than a material filter (notably vertically-grown wetland reeds).
	bool block_at(int x, int y, int z) const;
	bool has_full_top_state(int x, int y, int z) const
	{
		return full_top_state_cells.contains({x, y, z});
	}

	// Highest occupied absolute Y in an inclusive column interval.  Tree canopy
	// placement samples this before writing leaves, just as Rust does, so a low
	// roof only culls intersecting leaves instead of the complete canopy.
	std::optional<int> highest_block_between(int x, int z, int min_y, int max_y) const;

	//inline auto node_to_xz(const osmium::NodeRef &node)
	auto node_to_xz(const auto &node)
	{
		const auto pos2 = mg->ll_to_pos(
				{static_cast<ll_t>(node.y()) /
								static_cast<ll_t>(osmium::detail::coordinate_precision),
						static_cast<ll_t>(node.x()) /
								static_cast<ll_t>(osmium::detail::coordinate_precision)});
		// TODO: scale y
		return std::make_pair(pos2.X, pos2.Y);
	}

	// Full projected position for feature anchors. The legacy node_to_xz()
	// remains available for flat Arnis algorithms that only accept X/Z.
	inline v3pos_t node_to_position(const auto &node, double altitude = 0.0) const
	{
		return mg->ll_to_pos3({static_cast<ll_t>(node.location().lat()),
									  static_cast<ll_t>(node.location().lon())},
				altitude);
	}

	std::pair<int, int> get_min_coords() const;

	std::pair<int, int> get_max_coords() const;
	int get_absolute_y(int x, int y, int z) const;
	int get_ground_level(int x, int z) const;
	// Rust-compatible terrain relief scale; absent without sampled elevation or
	// when the terrain top is softened and therefore no longer affine.
	std::optional<double> elevation_blocks_per_meter() const;
	// Ground's effective vertical scale; defaults to one block per metre when
	// no elevation-backed ground is attached, matching WorldEditor in Rust.
	double ground_blocks_per_meter() const;
	// Rust-compatible name for the ground Y already assigned by a road, track,
	// or cut at this column. Keep road_surface_y for existing Freeminer callers.
	std::optional<int> surface_override(int x, int z) const;
	std::optional<int> road_surface_y(int x, int z) const;
	std::optional<int> terrain_level(int x, int z) const;
	void set_water_field(std::shared_ptr<const water_depth::BigWaterField> field)
	{
		water_field = std::move(field);
	}
	std::optional<int> carved_bed(int x, int z) const;
	std::optional<int> lowest_carved_bed(int x, int z, int radius) const;
	std::optional<int> lowest_water_beside(int x, int z) const;
	bool water_stands_over_neighbour(int x, int z, int water_y) const;
	std::optional<double> terrain_level_exact(int x, int z) const;
	void register_road_surface_y(int x, int z, int y);
	void set_station_surface_levels(std::shared_ptr<const RoadSurfaceOverrides> levels)
	{
		station_surface_levels = std::move(levels);
	}
	RoadSurfaceOverrides take_road_surface_overrides();
	void register_lamp(int x, int z) { lamp_columns.emplace_back(x, z); }
	void register_furniture(std::vector<std::tuple<int, int, int>> cells)
	{
		furniture_cells.push_back(std::move(cells));
	}
	std::vector<std::vector<std::tuple<int, int, int>>> take_furniture()
	{
		return std::exchange(furniture_cells, {});
	}
	std::vector<std::pair<int, int>> take_lamps()
	{
		return std::exchange(lamp_columns, {});
	}
	void merge_road_surface_overrides(RoadSurfaceOverrides overrides);
	void merge_road_surface_overrides_in_regions(RoadSurfaceOverrides overrides,
			const std::unordered_set<std::pair<int, int>, XZCellHash> &regions);
	void release_road_surface_overrides(int region_x, int region_z);
	// Road elevations are generation-only inputs. Drop them after the final
	// world-style pass has consumed them, before backend persistence/finalization.
	void release_road_surface_overrides();
	bool water_source_is_enclosed(int x, int z) const;
	biome::Climate climate() const;
	std::optional<biome::Climate> local_climate(int x, int z) const;
	int get_water_level(int x, int z) const;
	bool is_lc_water(int x, int z) const;
	bool is_mapped_water(int x, int z) const;
	bool water_at(int x, int z) const;
	std::optional<Block> forest_floor_at(int x, int z) const;
	bool is_steep_land(int x, int z) const;
	bool land_cover_backs_trees(int x, int z) const;
	std::optional<std::optional<std::uint8_t>> canopy_top_m(
			int x, int z, int radius) const;
	std::optional<int> canopy_height_hint(int x, int z) const;
	std::optional<double> typical_mapped_tree_height_m() const;
	std::optional<trees::TreeSize> canopy_size_hint(int x, int z) const;
	uint8_t water_distance(int x, int z) const;

	bool check_for_block_absolute(int x, int y, int z,
			const std::optional<std::vector<Block>> &blocks = {},
			const std::optional<std::vector<Block>> &avoid = {}) const;

	bool block_exists_absolute(int x, int y, int z) const;
	bool check_for_block_type_absolute(int x, int y, int z, const Block &block) const;
	// Includes the writable voxel halo; empty without a voxel manipulator.
	std::pair<int, int> writable_y_bounds() const;

	std::optional<Block> get_block_absolute(int x, int y, int z) const;
	std::optional<BlockWithProperties> get_block_with_properties_absolute(
			int x, int y, int z) const;
	std::optional<std::string> block_name_absolute(int x, int y, int z) const;
	std::optional<std::string> block_name(const Block &block) const;

	bool cell_open_at(int x, int y, int z) const;

	bool set_block_if_absent_absolute(const Block &block, int x, int y, int z);
	// Fills a rectangular flat world's columns excluded by a polygon outline.
	void set_filler_outside_outline(int x, int z);
	bool set_block_with_properties_if_absent_absolute(
			const BlockWithProperties &bwp, int x, int y, int z);
	void register_support_column(int x, int z, const Block &block);
	std::optional<Block> support_column(int x, int z) const;
	std::vector<std::tuple<int, int, Block>> support_column_entries() const;

	void fill_column_absolute(
			const Block &block, int x, int z, int min_y, int max_y, bool skip_existing);
	// Fill a column with a height-dependent block, resolving world bounds and
	// column ownership once for the whole pass. Existing non-air cells are kept
	// when skip_existing is true, matching fill_column_absolute.
	void fill_column_with_absolute(int x, int z, int min_y, int max_y,
			const std::function<Block(int)> &block_at, bool skip_existing = true);
	// Fill completely untouched 16x16x16 sections below a terrain surface.
	// Returns true only when every section in the requested range was empty.
	bool bulk_fill_chunk_sections_below(int chunk_x, int chunk_z, int section_y_min,
			int section_y_max, const Block &block);

	void place_wall_banner(const Block &block, int x, int y, int z,
			const std::string &facing, const std::string &base_color,
			const std::vector<std::pair<std::string, std::string>> &patterns);

	void place_wall_banner(int x, int y, int z, const std::string &facing,
			const std::vector<std::pair<std::string, std::string>> &patterns);

	void fill_blocks(const Block &block, std::int32_t x1, std::int32_t y1,
			std::int32_t z1, std::int32_t x2, std::int32_t y2, std::int32_t z2,
			const std::optional<std::vector<Block>> &override_whitelist,
			const std::optional<std::vector<Block>> &override_blacklist);

	void fill_blocks_absolute(const Block &block, std::int32_t x1, std::int32_t y1,
			std::int32_t z1, std::int32_t x2, std::int32_t y2, std::int32_t z2,
			const std::optional<std::vector<Block>> &override_whitelist = {},
			const std::optional<std::vector<Block>> &override_blacklist = {});

	void fill_blocks(const Block &block, std::int32_t x1, std::int32_t y1,
			std::int32_t z1, std::int32_t x2, std::int32_t y2, std::int32_t z2);
};
}

using WorldEditor = world_editor::WorldEditor;
}
