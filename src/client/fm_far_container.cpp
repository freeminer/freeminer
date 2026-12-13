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

#include <algorithm>
#include <array>
#include <limits>
#include <optional>

#include "fm_far_container.h"
#include "fm_far_sample_cache.h"
#include "fm_far_trees.h"
#include "client.h"
#include "client/clientmap.h"
#include "constants.h"
#include "database/database.h"
#include "fm_far_calc.h"
#include "fm_far_node.h"
#include "irr_v3d.h"
#include "irrlichttypes.h"
#include "mapblock.h"
#include "mapgen/mapgen.h"
#include "mapgen/mapgen_earth.h"
#include "mapnode.h"
#include "nodedef.h"
#include "server.h"
#include "settings.h"

namespace farmesh
{
// Earth generates dry air above its seabed. Keep its calculated sea in the
// client preview even after an authoritative world-merge block supplies AIR.
// This returns a display sample; it never modifies the stored block.
inline MapNode applyFarWaterToAir(MapNode stored, const v3pos_t &pos, block_step_t step,
		Mapgen &mapgen, bool use_weather)
{
	if (stored.getContent() != CONTENT_AIR || !step || mapgen.getType() != MAPGEN_EARTH)
		return stored;

	const auto calculated = mapgen.visible_content(pos, use_weather, step);
	const auto content = calculated.getContent();
	if (content == CONTENT_AIR || content == CONTENT_IGNORE || content == CONTENT_UNKNOWN)
		return stored;
	if (mapgen.ndef->get(calculated).isLiquid() ||
			content == mapgen.visible_ice.getContent())
		return calculated;
	return stored;
}

static content_t farTreeLeaves(const NodeDefManager &ndef, FarTreeKind kind)
{
	for (const char *name : farTreeLeafNames(kind)) {
		content_t content;
		if (name && ndef.getId(name, content) && content != CONTENT_AIR &&
				content != CONTENT_IGNORE && content != CONTENT_UNKNOWN)
			return content;
	}
	return CONTENT_IGNORE;
}

static FarTreeKind farTreeKindAt(
		Mapgen &mapgen, const MapNode &ground, const v3pos_t &pos)
{
	const auto kind = farTreeKind(mapgen.ndef->get(ground).name);
	if (kind == FarTreeKind::none)
		return kind;
	return farTreeClimate(
			kind, mapgen.calcBlockHeat(pos, mapgen.seed, 0.0f, 0.0f, false));
}
}

struct FarContainer::Cache
{
	using Sample = std::pair<MapNode, bool>;
	struct Source
	{
		bool generated{};
		std::vector<MapNode> nodes;
	};
	farmesh::GridSampleCache<Sample> nodes;
	std::unordered_map<v2pos_t, pos_t> heights;
	struct Tree
	{
		pos_t x{}, y{}, z{};
		content_t leaves = CONTENT_IGNORE;
	};
	std::unordered_map<v2pos_t, Tree> trees;
	std::array<std::unordered_map<v3bpos_t, Source>, FARMESH_STEP_MAX> sources;
	std::array<std::unordered_map<v3bpos_t, bool>, FARMESH_STEP_MAX> columns;
	v3bpos_t player;
	uint8_t cell_pow;
	int range;
	uint8_t quality_pow;
	farmesh::ViewPtr view;

	Cache(Client *client, const v3pos_t &origin, pos_t side, block_step_t step) :
			nodes(origin, side, step)
	{
		const auto &map = client->getEnv().getClientMap();
		const auto &control = map.getControl();
		player = getNodeBlockPos(map.far_cam_pos_mesh);
		cell_pow = control.cell_size_pow;
		range = control.farmesh;
		quality_pow = control.farmesh_quality_pow;
		view = std::atomic_load(&control.farmesh_view);
	}

	auto params(const v3bpos_t &pos, bool storage_cell) const
	{
		return farmesh::getFarParams(
				player, cell_pow, range, quality_pow, pos, storage_cell, view.get());
	}
};

FarContainer::FarContainer(Client *client) :
		m_client{client},
		m_surface_depth{std::clamp(g_settings->getS32("farmesh_surface_depth"), -1, 16)}
{
}

FarContainer::FarContainer(const FarContainer &source, const v3pos_t &origin, pos_t side,
		block_step_t step) :
		m_client(source.m_client), m_surface_depth(source.m_surface_depth),
		m_cache(std::make_unique<Cache>(source.m_client, origin, side, step)),
		m_mg(source.m_mg), use_weather(source.use_weather),
		have_params(source.have_params)
{
}

FarContainer::~FarContainer() = default;

std::pair<const MapNode, bool> FarContainer::getNodeRefAndVisible(
		const v3pos_t &pos, block_step_t step)
{
	if (!m_cache) {
		// The client-wide container holds settings. Direct queries also get an
		// isolated sampler instead of leaving stale thread-local blocks behind.
		FarContainer sampler(*this, pos, 1, 0);
		return sampler.getNodeRefAndVisible(pos, step);
	}
	return m_cache->nodes.get(pos, [&]() -> Cache::Sample { return sample(pos, step); });
}

std::pair<const MapNode, bool> FarContainer::sample(const v3pos_t &pos, block_step_t step)
{
	// The curved preview reconstructs the geographic surface, so its occupancy
	// and material must come from the same projection as its vertices. Merged
	// voxel samples can lie below the seabed or contain interior rock; projecting
	// those materials onto the shell would erase oceans and surface climate.
	if (step) {
		if (auto *earth = dynamic_cast<MapgenEarth *>(m_mg);
				earth && earth->projection.curved)
			return {earth->visible_content(pos, use_weather, step), false};
	}
	const auto block_pos = getNodeBlockPos(pos);
	auto &client_map = m_client->getEnv().getClientMap();
	const auto tree_result = m_cache->params(block_pos, true);
	if (tree_result) {
		const auto source_step = tree_result->step;
		const v3bpos_t &bpos_aligned = tree_result->pos;
		if (source_step >= FARMESH_STEP_MAX)
			return {m_mg->visible_transparent, false};
		const auto load_source = [&](block_step_t source_step, const v3bpos_t &source_pos,
										 bool load_from_disk) -> const Cache::Source & {
			auto [source_it, inserted] =
					m_cache->sources[source_step].try_emplace(source_pos);
			auto &source = source_it->second;
			if (!inserted)
				return source;

			MapBlockPtr block;
			if (!source_step) {
				// Full-resolution blocks are received into the normal client map.
				block = client_map.getBlock(source_pos, false, true);
			} else {
				const auto &storage = client_map.far_blocks_storage[source_step];
				const auto lock = storage.lock_shared_rec();
				if (auto it = storage.find(source_pos); it != storage.end())
					block = it->second.block;
			}

			if (!block && load_from_disk &&
					!m_client->m_simple_singleplayer_mode
					// TODO: remove and fix
					&& !have_params
					// ====
			) {
				const auto loadBlock = [this, &client_map](const auto &bpos,
											   const auto step) -> MapBlockPtr {
					auto *dbase = GetFarDatabase(
							{}, m_client->far_dbases, m_client->m_world_path, step);
					if (!dbase) {
						return {};
					}
					MapBlockPtr block = client_map.createBlankBlockNoInsert(bpos);

					std::string blob;
					dbase->loadBlock(bpos, &blob);
					if (!blob.length()) {
						return {};
					}

					std::istringstream is(blob, std::ios_base::binary);

					u8 version = SER_FMT_VER_INVALID;
					is.read((char *)&version, 1);

					if (is.fail()) {
						return {};
					}

					// Read basic data
					if (!block->deSerialize(is, version, true)) {
						return {};
					}
					return block;
				};

				block = loadBlock(source_pos, source_step);
			}
			if (block) {
				// Copy while locked: received data can replace/reallocate the source
				// during this job. Face and neighbour passes must see the same nodes.
				const auto lock = block->lock_shared_rec();
				source.generated = block->isGenerated();
				if (source.generated) {
					source.nodes.reserve(MAP_BLOCKSIZE * MAP_BLOCKSIZE * MAP_BLOCKSIZE);
					for (pos_t z = 0; z < MAP_BLOCKSIZE; ++z)
						for (pos_t y = 0; y < MAP_BLOCKSIZE; ++y)
							for (pos_t x = 0; x < MAP_BLOCKSIZE; ++x)
								source.nodes.push_back(
										block->getNodeNoLock(v3pos_t(x, y, z)));
				}
			}
			return source;
		};

		// Only use the selected step: updates to other LODs do not invalidate this
		// mesh. Missing samples at this step must use the mapgen fallback below.
		const auto &source = load_source(source_step, bpos_aligned, true);
		if (source.generated) {
			const v3pos_t rel = pos - bpos_aligned * MAP_BLOCKSIZE;
			const auto x = std::clamp<int>(rel.X >> source_step, 0, MAP_BLOCKSIZE - 1);
			const auto y = std::clamp<int>(rel.Y >> source_step, 0, MAP_BLOCKSIZE - 1);
			const auto z = std::clamp<int>(rel.Z >> source_step, 0, MAP_BLOCKSIZE - 1);
			const auto stored = source.nodes[(z * MAP_BLOCKSIZE + y) * MAP_BLOCKSIZE + x];
			if (stored.getContent() != CONTENT_IGNORE &&
					stored.getContent() != CONTENT_UNKNOWN) {
				// Three-dimensional mapgens can have several surfaces in a column.
				// Remove coarse tree samples only where the mapgen itself is empty.
				if (have_params && !m_mg->surface_2d() &&
						farmesh::farForestCoverStep(step)) {
					const auto &features = m_mg->ndef->get(stored);
					const auto tree = features.groups.find("tree");
					if ((farmesh::isLeaf(features) ||
								(tree != features.groups.end() && tree->second > 0)) &&
							!m_mg->visible(pos, {}, step))
						return {m_mg->visible_transparent, false};
				}
				// World-merge samples can promote a few leaves to an entire coarse
				// cell above the ground. Flatten tree and leaf samples for display,
				// only when server mapgen parameters are available.
				if (have_params && farmesh::farForestCoverStep(step) &&
						m_mg->surface_2d()) {
					const auto &features = m_mg->ndef->get(stored);
					const bool is_leaf = farmesh::isLeaf(features);
					const auto tree = features.groups.find("tree");
					const bool is_tree = is_leaf || (tree != features.groups.end() &&
															tree->second > 0);
					auto kind = farmesh::farTreeKind(features.name);
					if (is_tree || kind != farmesh::FarTreeKind::none) {
						auto [height, inserted] =
								m_cache->heights.try_emplace(v2pos_t(pos.X, pos.Z));
						if (inserted)
							height->second =
									m_mg->getGroundLevelAtPointStep(height->first, step);
						const auto ground = height->second;
						// Stored cells sample from the bottom of their source interval.
						// A pure tree sample in the next interval must not raise the surface.
						if (is_tree && pos.Y > ground)
							return {m_mg->visible_transparent, false};
						if (!is_leaf && ground > m_mg->water_level &&
								farmesh::farForestSurfaceCell(
										pos.Y, ground, int64_t(1) << step, false)) {
							if (is_tree) {
								const auto terrain = m_mg->visible_content(
										{pos.X, ground, pos.Z}, use_weather, step);
								kind = farmesh::farTreeKind(
										m_mg->ndef->get(terrain).name);
							}
							if (!is_tree)
								kind = farmesh::farTreeKindAt(
										*m_mg, stored, {pos.X, ground, pos.Z});
							if (is_tree || farmesh::farForestCovered(
												   kind, pos.X, pos.Z, m_mg->seed)) {
								const auto leaves =
										farmesh::farTreeLeaves(*m_mg->ndef, kind);
								if (leaves != CONTENT_IGNORE)
									return {MapNode(leaves, LIGHT_SUN), false};
							}
						}
					}
				}
				return {farmesh::applyFarWaterToAir(
								stored, pos, source_step, *m_mg, use_weather),
						false};
			}
		}

		// Calculated terrain is owned by the missing-data path. Defer every
		// synthesized node until after the far-block lookup so it can never be
		// composited with an available world-merge block.
		std::optional<MapNode> mapgen_fallback;
		bool underground_occluder_candidate = false;
		bool tree_fallback = false;
		std::optional<MapNode> fallback_without_trees;

		if (m_mg->surface_2d()) {
			auto [height_it, height_inserted] =
					m_cache->heights.try_emplace(v2pos_t(pos.X, pos.Z));
			if (height_inserted)
				height_it->second =
						m_mg->getGroundLevelAtPointStep(height_it->first, step);
			const auto surface_y = height_it->second;
			// Only samples strictly below the calculated surface may stand in as
			// invisible occluders for omitted world-merge blocks. Surface and water
			// samples still need visible mapgen fallback when their merge block is absent.
			underground_occluder_candidate = pos.Y < surface_y;

			// Estimate small canopies only for absent far data, using a fixed world
			// grid so positions do not move when the mesh LOD changes.
			const int64_t cell_size = int64_t(1) << step;
			const bool surface_sample = farmesh::farForestSurfaceCell(
					pos.Y, surface_y, cell_size, m_surface_depth >= 0);
			if (farmesh::farTreeCanopyStep(step) && surface_y > m_mg->water_level &&
					pos.Y > surface_y && pos.Y <= int64_t(surface_y) + 10 + cell_size &&
					!m_mg->visible_water_level(pos)) {
				const auto min_x = farmesh::farTreeGrid(int64_t(pos.X) - 3);
				const auto max_x = farmesh::farTreeGrid(int64_t(pos.X) + cell_size + 2);
				const auto min_z = farmesh::farTreeGrid(int64_t(pos.Z) - 3);
				const auto max_z = farmesh::farTreeGrid(int64_t(pos.Z) + cell_size + 2);
				for (auto gz = min_z; gz <= max_z && !mapgen_fallback; ++gz)
					for (auto gx = min_x; gx <= max_x && !mapgen_fallback; ++gx) {
						const auto hash = farmesh::farTreeHash(gx, gz, m_mg->seed);
						if (hash % 4 == 0)
							continue;
						const int64_t tx = gx * 16 + 4 + ((hash >> 8) % 8);
						const int64_t tz = gz * 16 + 4 + ((hash >> 16) % 8);
						if (tx < std::numeric_limits<pos_t>::min() ||
								tx > std::numeric_limits<pos_t>::max() ||
								tz < std::numeric_limits<pos_t>::min() ||
								tz > std::numeric_limits<pos_t>::max())
							continue;
						auto [it, inserted] = m_cache->trees.try_emplace(
								v2pos_t(static_cast<pos_t>(tx), static_cast<pos_t>(tz)));
						auto &tree = it->second;
						if (inserted) {
							tree.x = tx;
							tree.z = tz;
							tree.y = m_mg->getGroundLevelAtPointStep({tree.x, tree.z}, 0);
							if (tree.y > m_mg->water_level) {
								const auto ground = m_mg->visible_content(
										{tree.x, tree.y, tree.z}, use_weather, 0);
								const auto kind = farmesh::farTreeKindAt(
										*m_mg, ground, {tree.x, tree.y, tree.z});
								const char *names[2] = {};
								switch (kind) {
								case farmesh::FarTreeKind::deciduous:
									names[0] = "default:leaves";
									names[1] = "mcl_core:leaves";
									break;
								case farmesh::FarTreeKind::pine:
									names[0] = "default:pine_needles";
									names[1] = "mcl_core:spruceleaves";
									break;
								case farmesh::FarTreeKind::jungle:
									names[0] = "default:jungleleaves";
									names[1] = "mcl_core:jungleleaves";
									break;
								case farmesh::FarTreeKind::acacia:
									names[0] = "default:acacia_leaves";
									names[1] = "mcl_core:acacialeaves";
									break;
								default:
									break;
								}
								for (const char *name : names) {
									content_t content;
									if (name && m_mg->ndef->getId(name, content) &&
											content != CONTENT_AIR &&
											content != CONTENT_IGNORE &&
											content != CONTENT_UNKNOWN) {
										tree.leaves = content;
										break;
									}
								}
							}
						}
						if (tree.leaves != CONTENT_IGNORE &&
								farmesh::farTreeIntersects(pos.X, pos.Y, pos.Z, cell_size,
										tree.x, tree.y, tree.z) &&
								int64_t(pos.Y) - cell_size + 1 > surface_y) {
							mapgen_fallback = MapNode(tree.leaves, LIGHT_SUN);
							tree_fallback = true;
						}
					}
			}

			// Far-mesh sea fallback is visual only. Retain calculated water between
			// below-sea-level terrain and water_level when no merged block is available.
			if (pos.Y > surface_y && m_mg->visible_water_level(pos)) {
				const auto fill = m_mg->visible_content(pos, use_weather, step);
				const auto content = fill.getContent();
				if (content != CONTENT_IGNORE && content != CONTENT_UNKNOWN &&
						content != CONTENT_AIR) {
					mapgen_fallback = fill;
				}
			}

			if (m_surface_depth >= 0) {
				if (!mapgen_fallback && surface_sample) {
					// Far cells end at the sampled Y and expand downward. The cell that
					// contains the terrain surface therefore normally has its sample just
					// above the exact height. Retain its calculated weather-dependent
					// surface material for the missing-block fallback.
					const auto fill = m_mg->visible_content(
							v3pos_t(pos.X, surface_y, pos.Z), use_weather, step);
					const auto content = fill.getContent();
					if (content != CONTENT_IGNORE && content != CONTENT_UNKNOWN &&
							content != CONTENT_AIR) {
						// Defer synthesized terrain until stored surface data was tried.
						mapgen_fallback = fill;
						// ===
					}
				}
				const auto preserved_depth =
						static_cast<pos_t>(m_surface_depth) * cell_size;
				// At depth zero the surface sample also satisfies this boundary.
				// Do not let the deep-fill optimization bypass stored road data there.
				const bool fill_deep =
						!mapgen_fallback && pos.Y <= surface_y - preserved_depth;
				if (fill_deep) {
					const auto fill = m_mg->visible_surface;
					const auto content = fill.getContent();
					if (content != CONTENT_IGNORE && content != CONTENT_UNKNOWN &&
							content != CONTENT_AIR) {
						// Filling deep missing terrain suppresses cave and fragment
						// faces without repeatedly evaluating the mapgen material.
						mapgen_fallback = fill;
					}
				}
			}
			// Forest cover is the surface material, so it has the same height
			// as the terrain even when a far cell spans many nodes. Retain the
			// original fallback for columns owned by merged world data.
			if (farmesh::farForestCoverStep(step) && surface_y > m_mg->water_level &&
					surface_sample) {
				const MapNode ground = m_mg->visible_content(
						{pos.X, surface_y, pos.Z}, use_weather, step);
				const auto kind =
						farmesh::farTreeKindAt(*m_mg, ground, {pos.X, surface_y, pos.Z});
				if (farmesh::farForestCovered(kind, pos.X, pos.Z, m_mg->seed)) {
					const auto leaves = farmesh::farTreeLeaves(*m_mg->ndef, kind);
					if (leaves != CONTENT_IGNORE) {
						fallback_without_trees = mapgen_fallback;
						mapgen_fallback = MapNode(leaves, LIGHT_SUN);
						tree_fallback = true;
					}
				}
			}
		}

		// World merge deliberately omits completely empty blocks. If another
		// generated block exists in this X/Z mesh column, the column is nevertheless
		// owned by world merge. Return IGNORE as an invisible occluder for its absent
		// underground cells: the far mesher does not draw IGNORE itself, but it uses
		// it to suppress the artificial black sides of adjacent solid cells.
		// With depth limiting disabled, missing cells must reach mapgen even if
		// another generated block is present in their column. Column occupancy
		// does not establish that a missing cell is empty or safely hidden.
		if (((m_surface_depth >= 0 && underground_occluder_candidate) || tree_fallback) &&
				source_step < FARMESH_STEP_MAX) {
			const auto mesh_result = m_cache->params(block_pos, false);
			if (mesh_result && mesh_result->step == source_step) {
				const v3bpos_t column_key(
						bpos_aligned.X, mesh_result->pos.Y, bpos_aligned.Z);
				auto [it, inserted] =
						m_cache->columns[source_step].try_emplace(column_key, false);
				if (inserted) {
					const auto &storage = client_map.far_blocks_storage[source_step];
					const auto storage_lock = storage.lock_shared_rec();
					const bpos_t step_width = static_cast<bpos_t>(1) << source_step;
					const bpos_t count = static_cast<bpos_t>(1) << m_cache->cell_pow;
					for (bpos_t y = 0; y < count; ++y) {
						const v3bpos_t p(column_key.X, column_key.Y + y * step_width,
								column_key.Z);
						const auto block_it = storage.find(p);
						if (block_it != storage.end() && block_it->second.block &&
								block_it->second.block->isGenerated()) {
							it->second = true;
							break;
						}
					}
				}
				if (it->second) {
					if (m_surface_depth >= 0 && underground_occluder_candidate)
						return {MapNode(CONTENT_IGNORE), false};
					mapgen_fallback = fallback_without_trees;
				}
			}
		}

		// No generated world-merge block was available; only now may mapgen
		// supply the retained fallback node.
		if (mapgen_fallback)
			return {*mapgen_fallback, false};
	}

	// Non-heightmap terrain may have overhangs or multiple exposed surfaces.
	// Test each cell and its upper neighbour instead of using a column height.
	if (step && !m_mg->surface_2d() &&
			int64_t(pos.Y) + (int64_t(1) << step) <= std::numeric_limits<pos_t>::max()) {
		const auto stride = static_cast<pos_t>(int64_t(1) << step);
		const v3pos_t above(pos.X, pos.Y + stride, pos.Z);
		const bool solid = m_mg->visible(pos, {}, step);
		if (!solid && farmesh::farTreeCanopyStep(step)) {
			for (int64_t depth = stride; depth <= 9 + stride; depth += stride) {
				const int64_t ground_y = int64_t(pos.Y) - depth;
				if (ground_y <= m_mg->water_level ||
						ground_y < std::numeric_limits<pos_t>::min())
					break;
				const v3pos_t below(pos.X, static_cast<pos_t>(ground_y), pos.Z);
				if (!m_mg->visible(below, {}, step))
					continue;
				const auto ground = m_mg->visible_content(below, use_weather, step);
				const auto kind = farmesh::farTreeKindAt(*m_mg, ground, below);
				const auto gx = farmesh::farTreeGrid(pos.X);
				const auto gz = farmesh::farTreeGrid(pos.Z);
				if (kind != farmesh::FarTreeKind::none &&
						farmesh::farTreeHash(gx, gz, m_mg->seed) % 4 != 0 &&
						farmesh::farTreeIntersects(pos.X, pos.Y, pos.Z, stride,
								gx * 16 + 8, below.Y, gz * 16 + 8)) {
					const auto leaves = farmesh::farTreeLeaves(*m_mg->ndef, kind);
					if (leaves != CONTENT_IGNORE)
						return {MapNode(leaves, LIGHT_SUN), false};
				}
				break;
			}
		}
		if (solid && !m_mg->visible(above, {}, step) && pos.Y > m_mg->water_level &&
				farmesh::farForestCoverStep(step)) {
			const auto ground = m_mg->visible_content(pos, use_weather, step);
			const auto kind = farmesh::farTreeKindAt(*m_mg, ground, pos);
			if (farmesh::farForestCovered(kind, pos.X, pos.Z, m_mg->seed)) {
				const auto leaves = farmesh::farTreeLeaves(*m_mg->ndef, kind);
				if (leaves != CONTENT_IGNORE)
					return {MapNode(leaves, LIGHT_SUN), false};
			}
		}
	}

	if (const auto v = m_mg->visible_content(pos, use_weather, step);
			v.getContent() != CONTENT_IGNORE && v.getContent() != CONTENT_UNKNOWN) {
		const auto visible = m_mg->surface_2d() && v.getContent() != CONTENT_AIR;
		return {v, visible};
	}

	return {m_mg->visible_transparent, false};
};
