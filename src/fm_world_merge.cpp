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
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <functional>
#include <future>
#include <limits>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "constants.h"
#include "database/database.h"
#include "irr_v3d.h"
#include "irrlichttypes.h"
#include "log.h"
#include "map.h"
#include "mapblock.h"
#include "mapnode.h"
#include "nodedef.h"
#include "profiler.h"
#include "server.h"
#include "fm_world_merge.h"
#include "fm_world_merge_enclosure.h"
#include "fm_far_node.h"

static video::SColor get_light_source_color(const ContentFeatures &cf)
{
	auto has_custom_color = [](const video::SColor &color) {
		return color.getAlpha() != 255 || color.getRed() != 255 ||
			   color.getGreen() != 255 || color.getBlue() != 255;
	};

	if (has_custom_color(cf.color))
		return cf.color;

	for (const auto &tile : cf.tiledef) {
		if (tile.has_color)
			return tile.color;
	}

	if (cf.post_effect_color.getAlpha())
		return video::SColor(255, cf.post_effect_color.getRed(),
				cf.post_effect_color.getGreen(), cf.post_effect_color.getBlue());

	return video::SColor(255, 255, 255, 255);
}

static const auto load_block = [](Map *smap, MapDatabase *dbase,
									   const v3bpos_t &pos) -> MapBlockPtr {
	auto block = loadBlockNoStore(smap, dbase, pos);
	if (!block) {
		return {};
	}
	if (!block->isGenerated()) {
		return {};
	}
	return block;
};

static int16_t average_climate(int64_t sum, size_t count)
{
	if (!count)
		return 0;

	if (sum >= 0)
		return static_cast<int16_t>(
				(sum + static_cast<int64_t>(count / 2)) / static_cast<int64_t>(count));

	return static_cast<int16_t>(
			(sum - static_cast<int64_t>(count / 2)) / static_cast<int64_t>(count));
}

static uint64_t valid_update_time(uint64_t timestamp)
{
	if (timestamp == std::numeric_limits<uint64_t>::max() ||
			timestamp == std::numeric_limits<uint32_t>::max())
		return 0;
	return timestamp;
}

static uint64_t newest_block_time(const MapBlockPtr &block)
{
	if (!block)
		return 0;

	const auto heat_time = valid_update_time(block->heat_last_update.load());
	const auto humidity_time = valid_update_time(block->humidity_last_update.load());
	return std::max<uint64_t>(
			block->getActualTimestamp(), std::max(heat_time, humidity_time));
}

static bool within_lazy_window(uint64_t source_time, uint64_t target_time, uint32_t lazy)
{
	if (!lazy)
		return false;
	if (source_time < target_time)
		return true;
	return source_time - target_time < lazy;
}

MapBlock::light_points_t world_merge::reduceFarLightPoints(
		const MapBlock::light_points_t &lights, block_step_t far_step)
{
	// Four regions along each axis of the destination block. The fixed local
	// allowance preserves isolated lamps and roads instead of making them pay
	// for dense city lights elsewhere in the block. Larger LODs use larger
	// regions, without repeatedly thinning regions already below the allowance.
	constexpr size_t lights_per_region = 8;
	const auto region_shift = std::min<unsigned>(
			MAP_BLOCKP - 2 + far_step, std::numeric_limits<pos_t>::digits - 1);
	const int64_t region_width = int64_t{1} << region_shift;
	const auto region_axis = [region_width](pos_t coordinate) -> pos_t {
		const int64_t value = coordinate;
		// Floor division keeps negative positions in the correct world cell.
		return static_cast<pos_t>(value / region_width - (value % region_width < 0));
	};
	const auto position_hash = [](const v3pos_t &pos) {
		uint64_t hash = 0xcbf29ce484222325ULL;
		for (const auto coordinate : {pos.X, pos.Y, pos.Z}) {
			hash ^= static_cast<uint64_t>(static_cast<int64_t>(coordinate));
			hash *= 0x100000001b3ULL;
		}
		// Fixed mixing and a coordinate tie-break avoid container-order and
		// platform-dependent std::hash choices between equally bright lights.
		hash ^= hash >> 30;
		hash *= 0xbf58476d1ce4e5b9ULL;
		hash ^= hash >> 27;
		hash *= 0x94d049bb133111ebULL;
		return hash ^ (hash >> 31);
	};
	struct Candidate
	{
		v3pos_t pos;
		v3pos_t region;
		MapBlock::light_t light;
		u8 level;
		uint64_t rank;
	};
	std::vector<Candidate> candidates;
	candidates.reserve(lights.size());
	for (const auto &[pos, light] : lights) {
		const auto level = MapBlock::getLightPointLevel(light);
		if (!level)
			continue;
		candidates.push_back(
				{pos, {region_axis(pos.X), region_axis(pos.Y), region_axis(pos.Z)}, light,
						level, position_hash(pos)});
	}
	const auto position_less = [](const v3pos_t &a, const v3pos_t &b) {
		if (a.X != b.X)
			return a.X < b.X;
		if (a.Y != b.Y)
			return a.Y < b.Y;
		return a.Z < b.Z;
	};
	std::sort(candidates.begin(), candidates.end(), [&](const auto &a, const auto &b) {
		if (a.region != b.region)
			return position_less(a.region, b.region);
		if (a.level != b.level)
			return a.level > b.level;
		if (a.rank != b.rank)
			return a.rank < b.rank;
		return position_less(a.pos, b.pos);
	});

	MapBlock::light_points_t reduced;
	// A parent normally contains 4^3 regions, with at most eight lights each.
	reduced.reserve(std::min<size_t>(candidates.size(), 4 * 4 * 4 * lights_per_region));
	v3pos_t region;
	size_t retained = 0;
	for (const auto &candidate : candidates) {
		if (!retained || region != candidate.region) {
			region = candidate.region;
			retained = 0;
		}
		if (retained == lights_per_region)
			continue;
		// Retain an actual source's position, color and intensity. Summing the
		// discarded lights into it would over-brighten dense areas again.
		reduced.emplace(candidate.pos, candidate.light);
		++retained;
	}
	return reduced;
}

std::optional<size_t> world_merge::selectFarNodeIndex(
		const std::array<MapNode, 8> &samples, const std::array<bool, 8> *exposed,
		const NodeDefManager *ndef)
{
	constexpr size_t main_sample = 3;
	size_t valid_count = 0;
	size_t solid_count = 0;
	bool has_opaque_structure = false;
	std::optional<size_t> flowing_index;
	std::optional<size_t> leaf_index;
	size_t leaf_count = 0;
	bool has_non_tree_structure = false;
	const auto is_flowing = [&](content_t content) {
		return ndef && ndef->get(content).liquid_type == LIQUID_FLOWING;
	};
	// A complete horizontal source-liquid layer represents a continuous surface.
	// Keep it even when the other half of the coarse cell is air or riverbed.
	if (ndef) {
		constexpr std::array<size_t, 4> upper{{0, 4, 5, 7}};
		constexpr std::array<size_t, 4> lower{{1, 2, 3, 6}};
		const auto full_source = [&](const auto &layer) {
			const auto content = samples[layer[0]].getContent();
			return content != CONTENT_IGNORE && content != CONTENT_UNKNOWN &&
				   ndef->get(content).liquid_type == LIQUID_SOURCE &&
				   std::all_of(layer.begin(), layer.end(), [&](size_t index) {
					   return samples[index].getContent() == content;
				   });
		};
		if (full_source(upper))
			return upper[0];
		if (full_source(lower) &&
				std::all_of(upper.begin(), upper.end(), [&](size_t index) {
					return samples[index].getContent() == CONTENT_AIR;
				}))
			return lower[0];
	}

	for (size_t i = 0; i < samples.size(); ++i) {
		const auto content = samples[i].getContent();
		if (content == CONTENT_IGNORE || content == CONTENT_UNKNOWN)
			continue;
		// Flowing liquids are a last resort; even air takes precedence.
		if (is_flowing(content)) {
			if (!flowing_index || i == main_sample)
				flowing_index = i;
			continue;
		}
		++valid_count;
		if (content != CONTENT_AIR) {
			++solid_count;
			if (ndef) {
				const auto &features = ndef->get(content);
				const auto leaves = features.groups.find("leaves");
				if (leaves != features.groups.end() && leaves->second > 0) {
					++leaf_count;
					if (!leaf_index || i == main_sample)
						leaf_index = i;
				}
				if (farmesh::isOpaqueStructure(features) &&
						(leaves == features.groups.end() || leaves->second <= 0)) {
					has_opaque_structure = true;
					const auto tree = features.groups.find("tree");
					if (tree == features.groups.end() || tree->second <= 0)
						has_non_tree_structure = true;
				}
			}
		}
	}
	// Keep supported foliage around trunks and in sparse canopy edges, while
	// preserving walls and terrain where foliage overlaps a solid structure.
	if (leaf_count >= 2 && !has_non_tree_structure)
		return leaf_index;

	if (!valid_count)
		return flowing_index;

	// A tie is solid so a flat surface with four samples above and four below
	// remains closed. Sparse solids no longer survive merely because they happen
	// to contain the grid-aligned sample.
	const bool select_solid = solid_count * 2 >= valid_count;
	// Glass or foliage may cover ground or a wall in the upper samples. Do not let
	// that transparent cover replace the structure of the entire coarse cell.
	// Filter only the material vote: sparse cover must still lose to air.
	const auto material_candidate = [&](content_t content) {
		return content != CONTENT_IGNORE && content != CONTENT_UNKNOWN &&
			   !is_flowing(content) && (content != CONTENT_AIR) == select_solid &&
			   !(select_solid && has_opaque_structure &&
					   farmesh::isTransparentCover(ndef->get(content)));
	};
	std::array<bool, 8> material_candidates;
	for (size_t i = 0; i < samples.size(); ++i)
		material_candidates[i] = material_candidate(samples[i].getContent());
	// Occupancy remains volume-based, but material can come from the exposed
	// upper layer. This keeps grass, snow, roads, and similar surface covers from
	// being outvoted by the dirt or stone directly underneath them.
	constexpr std::array<uint8_t, 8> sample_y{{1, 0, 0, 0, 1, 1, 0, 1}};
	int selected_exposed_y = -1;
	if (select_solid && exposed) {
		for (size_t i = 0; i < samples.size(); ++i) {
			if ((*exposed)[i] && material_candidates[i]) {
				selected_exposed_y =
						std::max(selected_exposed_y, static_cast<int>(sample_y[i]));
			}
		}
	}
	std::optional<size_t> best_index;
	size_t best_count = 0;

	for (size_t i = 0; i < samples.size(); ++i) {
		const auto content = samples[i].getContent();
		if (!material_candidates[i] ||
				(selected_exposed_y >= 0 &&
						(!(*exposed)[i] || sample_y[i] != selected_exposed_y)))
			continue;

		size_t count = 0;
		for (size_t candidate_index = 0; candidate_index < samples.size();
				++candidate_index) {
			if (samples[candidate_index].getContent() == content &&
					(selected_exposed_y < 0 ||
							((*exposed)[candidate_index] &&
									sample_y[candidate_index] == selected_exposed_y)))
				++count;
		}
		// Preserve the grid-aligned surface material when it has support from
		// another sample. Occupancy was already decided above, so this keeps road
		// edges without bringing sparse underground fragments back.
		if (select_solid && solid_count < valid_count && i == main_sample && count > 1)
			count += 2;

		if (!best_index || count > best_count ||
				(count == best_count && i == main_sample)) {
			best_index = i;
			best_count = count;
		}
	}

	return best_index;
}

bool WorldMerger::useAggressiveEnclosure()
{
	bool enabled = true;
	g_settings->getBoolNoEx("world_merge_aggressive_enclosure", enabled);
	return enabled;
}

WorldMerger::~WorldMerger()
{
	std::future<void> async;
	{
		std::lock_guard<std::mutex> lock(changed_blocks_mutex);
		async = std::move(last_async);
	}
	if (async.valid())
		async.wait();
	merge_changed();
}

WorldMerger::one_block_stat_t WorldMerger::merge_one_block(MapDatabase *dbase,
		MapDatabase *dbase_up, const v3bpos_t &bpos_aligned, block_step_t step)
{
	const auto step_pow = 1;
	const auto step_size = 1 << step_pow;
	std::unordered_map<v3bpos_t, MapBlockPtr> blocks;
	uint32_t timestamp = 0;
	int64_t heat_sum = 0;
	int64_t humidity_sum = 0;
	int64_t heat_add_sum = 0;
	int64_t humidity_add_sum = 0;
	v3f wind_sum;
	size_t wind_count = 0;
	uint64_t heat_last_update = 0;
	uint32_t humidity_last_update = 0;
	one_block_stat_t one_step_stat;
	using light_points_t = std::unordered_map<v3pos_t, MapBlock::light_t>;
	std::unordered_map<v3bpos_t, light_points_t> generated_light_points;
	// Cache source-neighbour blocks used by six-sided light exposure checks.
	std::unordered_map<v3bpos_t, MapBlockPtr> light_neighbor_blocks;
	std::unordered_map<v3bpos_t, MapBlockPtr> surface_neighbor_blocks;
	{
		for (bpos_t x = 0; x < step_size; ++x)
			for (bpos_t y = 0; y < step_size; ++y)
				for (bpos_t z = 0; z < step_size; ++z) {
					const v3pos_t rpos(x, y, z);
					const v3bpos_t nbpos(bpos_aligned.X + (x << step),
							bpos_aligned.Y + (y << step), bpos_aligned.Z + (z << step));
					MapBlockPtr nblock;
					if (!step) {
						const auto block = smap->getBlock(nbpos);
						if (block && block->isGenerated()) {
							nblock = block;
						}
					}
					if (!nblock) {
						nblock = load_block(smap, dbase, nbpos);
						if (!nblock || !nblock->isGenerated()) {
							continue;
						}
					}
					if (require_lighting_complete && !step) {
						const bool incomplete = nblock->getLightingComplete() != 0xffff;
						if (request_lighting_func
										? request_lighting_func(nbpos, incomplete)
										: incomplete) {
							one_step_stat.deferred = true;
							continue;
						}
						// Synchronous repair may replace a disk-only snapshot.
						if (incomplete && request_lighting_func) {
							auto refreshed = smap->getBlock(nbpos);
							if (!refreshed || !refreshed->isGenerated())
								refreshed = load_block(smap, dbase, nbpos);
							if (!refreshed || !refreshed->isGenerated())
								continue;
							nblock = std::move(refreshed);
						}
					}
					if (const auto ts = nblock->getActualTimestamp(); ts > timestamp)
						timestamp = ts;
					heat_sum += nblock->heat;
					humidity_sum += nblock->humidity;
					heat_add_sum += nblock->heat_add;
					humidity_add_sum += nblock->humidity_add;
					const auto wind = nblock->wind.load();
					if (std::isfinite(wind.X) && std::isfinite(wind.Y) &&
							std::isfinite(wind.Z)) {
						wind_sum += wind;
						++wind_count;
					}
					if (const auto ts = nblock->heat_last_update.load();
							ts > heat_last_update) {
						heat_last_update = ts;
					}
					if (const auto ts = nblock->humidity_last_update.load();
							ts > humidity_last_update) {
						humidity_last_update = ts;
					}
					blocks[rpos] = nblock;
				}
	}
	if (one_step_stat.deferred)
		return one_step_stat;
	const auto finish_lighting = [&]() {
		if (!step && finish_lighting_func)
			for (bpos_t x = 0; x < step_size; ++x)
				for (bpos_t y = 0; y < step_size; ++y)
					for (bpos_t z = 0; z < step_size; ++z)
						finish_lighting_func(bpos_aligned + v3bpos_t(x, y, z));
	};

	if (!timestamp && get_time_func) {
		timestamp = get_time_func();
	}

	MapBlockPtr block_up;

	if (partial) {
		block_up = load_block(smap, dbase_up, bpos_aligned);
		if (block_up && lazy_up) {
			// actionstream << "s=" << step <<" at=" << block_up->getActualTimestamp() << " t=" << block_up->getTimestamp() <<  " myts=" << timestamp << "\n";
			const auto source_time = std::max<uint64_t>(
					timestamp, std::max<uint64_t>(valid_update_time(heat_last_update),
									   valid_update_time(humidity_last_update)));
			if (within_lazy_window(source_time, newest_block_time(block_up), lazy_up)) {
				finish_lighting();
				return {};
			}
		}
	}

	if (!block_up) {
		block_up = smap->createBlankBlockNoInsert(bpos_aligned);
	}

	block_up->setTimestampNoChangedFlag(timestamp);
	const auto climate_blocks = blocks.size();
	if (climate_blocks) {
		block_up->heat = average_climate(heat_sum, climate_blocks);
		block_up->humidity = average_climate(humidity_sum, climate_blocks);
		block_up->heat_add = average_climate(heat_add_sum, climate_blocks);
		block_up->humidity_add = average_climate(humidity_add_sum, climate_blocks);
		block_up->heat_last_update = heat_last_update;
		block_up->humidity_last_update = humidity_last_update;
		block_up->wind = wind_count ? wind_sum / static_cast<float>(wind_count) : v3f();
	}

	// Read a source node across both coarse-cell and mapblock boundaries.
	// World-merge blocks loaded outside the live map are retained in a small local
	// cache so an exposed border lamp is tested against all six actual neighbours.
	const auto get_light_neighbor = [&](const MapBlockPtr &source_block,
											const v3pos_t &node_pos) -> MapNode {
		const auto node_bpos = getNodeBlockPos(node_pos);
		MapBlockPtr node_block;
		if (source_block && source_block->getPos() == node_bpos) {
			node_block = source_block;
		} else if (!step) {
			const v3bpos_t relative_bpos = node_bpos - bpos_aligned;
			if (const auto block_it = blocks.find(relative_bpos);
					block_it != blocks.end()) {
				node_block = block_it->second;
			} else {
				auto [cache_it, inserted] = light_neighbor_blocks.try_emplace(node_bpos);
				if (inserted) {
					auto loaded = smap->getBlock(node_bpos);
					if (!loaded || !loaded->isGenerated())
						loaded = load_block(smap, dbase, node_bpos);
					cache_it->second = std::move(loaded);
				}
				node_block = cache_it->second;
			}
		}

		if (!node_block || !node_block->isGenerated())
			return MapNode(CONTENT_IGNORE);
		return node_block->getNodeNoLock(node_pos - node_block->getPosRelative());
	};

	size_t not_empty_nodes{};
	world_merge::FarBlockEnclosure enclosure(aggressive_enclosure);
	{
		const auto block_size = MAP_BLOCKSIZE;
		for (pos_t x = 0; x < block_size; ++x)
			for (pos_t y = 0; y < block_size; ++y)
				for (pos_t z = 0; z < block_size; ++z) {
					const v3pos_t npos(x, y, z);
					const v3bpos_t bbpos(x >> (MAP_BLOCKP - step_pow),
							y >> (MAP_BLOCKP - step_pow), z >> (MAP_BLOCKP - step_pow));

					const auto block_it = blocks.find(bbpos);
					if (block_it == blocks.end() || !block_it->second) {
						continue;
					}
					const auto &block = block_it->second;

					const v3pos_t lpos((x << step_pow) % MAP_BLOCKSIZE,
							(y << step_pow) % MAP_BLOCKSIZE,
							(z << step_pow) % MAP_BLOCKSIZE);
					// Resolve samples through the loaded 2x2x2 source-block group so
					// surface exposure is correct at a source mapblock boundary as well.
					const auto get_source_node = [&](v3pos_t sample_pos) {
						// Most samples are inside the current source block. Avoid a hash
						// lookup and coordinate division for each of those node reads.
						if (sample_pos.X < MAP_BLOCKSIZE &&
								sample_pos.Y < MAP_BLOCKSIZE &&
								sample_pos.Z < MAP_BLOCKSIZE)
							return block->getNodeNoLock(sample_pos);
						const v3bpos_t sample_bbpos{
								static_cast<bpos_t>(
										bbpos.X + sample_pos.X / MAP_BLOCKSIZE),
								static_cast<bpos_t>(
										bbpos.Y + sample_pos.Y / MAP_BLOCKSIZE),
								static_cast<bpos_t>(
										bbpos.Z + sample_pos.Z / MAP_BLOCKSIZE)};
						const auto sample_block_it = blocks.find(sample_bbpos);
						MapBlockPtr sample_block;
						if (sample_block_it != blocks.end()) {
							sample_block = sample_block_it->second;
						} else {
							const v3bpos_t source_pos(
									bpos_aligned.X + (sample_bbpos.X << step),
									bpos_aligned.Y + (sample_bbpos.Y << step),
									bpos_aligned.Z + (sample_bbpos.Z << step));
							auto [it, inserted] =
									surface_neighbor_blocks.try_emplace(source_pos);
							if (inserted) {
								if (!step)
									it->second = smap->getBlock(source_pos);
								if (!it->second || !it->second->isGenerated())
									it->second = load_block(smap, dbase, source_pos);
							}
							sample_block = it->second;
						}
						if (!sample_block || !sample_block->isGenerated())
							return MapNode(CONTENT_IGNORE);
						sample_pos.X %= MAP_BLOCKSIZE;
						sample_pos.Y %= MAP_BLOCKSIZE;
						sample_pos.Z %= MAP_BLOCKSIZE;
						return sample_block->getNodeNoLock(sample_pos);
					};
			// TODO: tune block selector

#if 0
// Simple grid aligned
										auto n = block->getNodeNoLock(lpos);
#else
					// Decide occupancy first, then select a material. Combining both
					// votes used to preserve sparse underground fragments.
					std::array<MapNode, 8> samples;
					samples.fill(MapNode(CONTENT_IGNORE));
					// Mark solids whose node immediately above propagates light.
					std::array<bool, 8> exposed{};
					bool known = true;
					uint8_t max_light_night = 0;
					const std::array<v3pos_t, 8> sample_dirs{{
							{0, 1, 0},
							{1, 0, 0},
							{0, 0, 1},
							{0, 0, 0},
							{1, 1, 0},
							{0, 1, 1},
							{1, 0, 1},
							{1, 1, 1},
					}};
					// Visibility filtering applies to each light candidate, not only
					// to the node that later wins coarse material selection.
					const std::array<v3pos_t, 6> side_dirs{{
							{-1, 0, 0},
							{1, 0, 0},
							{0, -1, 0},
							{0, 1, 0},
							{0, 0, -1},
							{0, 0, 1},
					}};
					for (size_t sample_index = 0; sample_index < sample_dirs.size();
							++sample_index) {
						const auto &dir = sample_dirs[sample_index];
						const auto p = lpos + dir;
						const auto n = get_source_node(p);
						const auto c = n.getContent();
						if (c == CONTENT_IGNORE || c == CONTENT_UNKNOWN) {
							known = false;
							continue;
						}
						samples[sample_index] = n;
						// Prefer visible upper material without changing the solid/air
						// occupancy decision for the coarse cell.
						if (c != CONTENT_AIR) {
							const auto above = get_source_node(p + v3pos_t(0, 1, 0));
							const auto above_content = above.getContent();
							if (above_content != CONTENT_IGNORE &&
									above_content != CONTENT_UNKNOWN) {
								const auto &above_features = ndef->get(above_content);
								const auto &above_lighting =
										ndef->getLightingFlags(above_content);
								exposed[sample_index] = above_content == CONTENT_AIR ||
														above_features.isLiquid() ||
														above_lighting.light_propagates;
							}
						}

						const auto &lf = ndef->getLightingFlags(c);
						if (const auto light_night = n.getLightRaw(LIGHTBANK_NIGHT, lf);
								light_night) {
							max_light_night = std::max(max_light_night, light_night);
						}
					}

					// Extract every exposed emitter before choosing the coarse terrain
					// material. Sparse street lamps normally lose that occupancy vote to air.
					if (farlights && !step) {
						for (size_t source_index = 0; source_index < samples.size();
								++source_index) {
							const auto source_content =
									samples[source_index].getContent();
							if (source_content == CONTENT_IGNORE ||
									source_content == CONTENT_UNKNOWN)
								continue;

							const auto &source_lf =
									ndef->getLightingFlags(source_content);
							if (!source_lf.light_source)
								continue;
							const auto source_pos = sample_dirs[source_index];
							const auto plpos =
									block->getPosRelative() + lpos + source_pos;
							const auto &source_features = ndef->get(source_content);
							if (source_features.isLiquid()) {
								bool connected_liquid = false;
								for (const auto &side_dir : side_dirs) {
									const auto side_content =
											get_light_neighbor(block, plpos + side_dir)
													.getContent();
									if (side_content != CONTENT_IGNORE &&
											side_content != CONTENT_UNKNOWN &&
											ndef->get(side_content).isLiquid()) {
										connected_liquid = true;
										break;
									}
								}
								if (connected_liquid)
									continue;
							}

							bool has_transparent_side = false;
							for (const auto &side_dir : side_dirs) {
								const auto side_content =
										get_light_neighbor(block, plpos + side_dir)
												.getContent();
								if (side_content == CONTENT_IGNORE ||
										side_content == CONTENT_UNKNOWN)
									continue;
								const auto &side_features = ndef->get(side_content);
								const auto &side_lf =
										ndef->getLightingFlags(side_content);
								if (side_content == CONTENT_AIR ||
										side_features.isLiquid() ||
										side_lf.light_propagates) {
									has_transparent_side = true;
									break;
								}
							}

							if (!has_transparent_side)
								continue;
							generated_light_points[bbpos].try_emplace(plpos,
									MapBlock::makeLightPoint(source_lf.light_source,
											get_light_source_color(
													ndef->get(source_content))));
						}
					}

					const auto selected =
							world_merge::selectFarNodeIndex(samples, &exposed, ndef);
					if (!selected)
						continue;
					auto n = samples[*selected];
					enclosure.record(npos, samples, n.getContent(), known, *ndef);

					if (max_light_night) {
						n.setLight(LIGHTBANK_NIGHT, max_light_night,
								ndef->getLightingFlags(n));
					}
#endif

					if ( //n.getContent() == CONTENT_AIR ||
							n.getContent() == CONTENT_IGNORE)
						continue;

					block_up->setNodeNoLock(npos, n, true);
					if (n.getContent() != CONTENT_AIR) {
						// TODO better check
						++not_empty_nodes;
					}
				}
	}
	enclosure.fillEnclosedCells(*block_up);
	// TODO: skip full air;
	// This block is not published yet; build its new light-point snapshot in place.
	block_up->m_light_points = std::make_shared<MapBlock::light_points_t>();
	if (farlights) {
		MapBlock::light_points_t candidates;
		for (const auto &[bpos, block] : blocks) {
			if (!block) {
				continue;
			}
			const light_points_t *light_points = nullptr;
			std::shared_ptr<MapBlock::light_points_t> source_light_points;
			if (!step) {
				const auto lights_it = generated_light_points.find(bpos);
				if (lights_it == generated_light_points.end())
					continue;
				light_points = &lights_it->second;
			} else {
				{
					const auto lock = block->lock_shared_rec();
					source_light_points = block->m_light_points;
				}
				light_points = source_light_points.get();
			}
			if (!light_points || light_points->empty())
				continue;

			one_step_stat.lights_count += light_points->size();
			for (const auto &[pos, light] : *light_points) {
				if (enclosure.containsFilledLight(pos, bpos_aligned, step + 1))
					continue;
				auto [it, inserted] = candidates.try_emplace(pos, light);
				// Positions normally belong to one child. Resolve duplicate input
				// deterministically as well, retaining the brighter original source.
				if (!inserted) {
					const auto level = MapBlock::getLightPointLevel(light);
					const auto old_level = MapBlock::getLightPointLevel(it->second);
					if (level > old_level || (level == old_level && light > it->second))
						it->second = light;
				}
			}
		}
		*block_up->m_light_points =
				world_merge::reduceFarLightPoints(candidates, step + 1);
		one_step_stat.lights_used = block_up->m_light_points->size();
	}

	// Sparse lamps may lose the terrain occupancy vote to air. Their retained
	// light points still need a saved/generated block for subsequent LODs.
	if (not_empty_nodes || !block_up->m_light_points->empty()) {
		block_up->setGenerated(true);
		if (!ServerMap::saveBlock(block_up.get(), dbase_up, m_map_compression_level)) {
			one_step_stat.deferred = true;
			return one_step_stat;
		}
		if (far_block_ready_func) {
			block_up->far_step = step + 1;
			far_block_ready_func(block_up, step + 1);
		}
	} else {
		dbase_up->deleteBlock(bpos_aligned);
	}
	finish_lighting();

	return one_step_stat;
}

bool WorldMerger::merge_one_step(
		block_step_t step, std::unordered_set<v3bpos_t> &blocks_todo)
{
	auto *dbase_current = GetFarDatabase(dbase.get(), far_dbases, save_dir, step);
	auto *dbase_up = GetFarDatabase({}, far_dbases, save_dir, step + 1);
	if (!dbase_up) {
		errorstream << "World merge: No database up for step " << (short)step << "\n";
		return true;
	}
	if (world_merge_load_all && blocks_todo.empty()) {
		actionstream << "World merge full load " << (short)step << '\n';
		std::vector<v3bpos_t> loadable_blocks;
		dbase_current->listAllLoadableBlocks(loadable_blocks);
		for (const auto &bpos : loadable_blocks) {
			blocks_todo.emplace(bpos);
		}
	}

	if (blocks_todo.empty()) {
		infostream << "World merge step " << (short)step << " nothing to do " << '\n';
		return false;
	}

	size_t cur_n = 0;

	const auto blocks_size = blocks_todo.size();
	infostream << "World merge "
			   //<< "run " << run
			   << " step " << (short)step << " blocks "
			   << blocks_size
			   //<< " per " << (porting::getTimeMs() - time_start) / 1000 << "s"
			   << " max_clients " << world_merge_max_clients << " throttle "
			   << world_merge_throttle << '\n';
	size_t processed = 0;

	const auto time_start = porting::getTimeMs();
	WorldMerger::one_block_stat_t stat_step;
	const auto printstat = [&]() {
		const auto time = porting::getTimeMs();

		infostream << "World merge "
				   // << "run " << run
				   << " " << cur_n << "/"
				   << blocks_size
				   //<< " blocks loaded " << m_server->getMap().m_blocks.size()
				   << " processed " << processed << " per " << (time - time_start) / 1000
				   << " lights " << stat_step.lights_used << "/" << stat_step.lights_count
				   << " speed " << processed / (((time - time_start) / 1000) ?: 1)
				   << '\n';
	};

	std::unordered_set<v3bpos_t> blocks_seen;
	std::unordered_set<v3bpos_t> blocks_deferred;
	std::unordered_set<v3bpos_t> blocks_processed;

	cur_n = 0;
	for (const auto &bpos : blocks_todo) {
		if (stop()) {
			if (require_lighting_complete)
				for (const auto &pending : blocks_todo)
					smap->changed_blocks_for_merge.emplace(pending);
			return true;
		}

		++cur_n;

		const bpos_t shift = step + 1;

		v3bpos_t bpos_aligned((bpos.X >> shift) << shift, (bpos.Y >> shift) << shift,
				(bpos.Z >> shift) << shift);
		if (blocks_seen.contains(bpos_aligned)) {
			continue;
		}
		blocks_seen.emplace(bpos_aligned);

		try {
			const auto stat_block =
					merge_one_block(dbase_current, dbase_up, bpos_aligned, step);
			if (stat_block.deferred) {
				blocks_deferred.emplace(bpos_aligned);
				if (require_lighting_complete && !step) {
					retry_deferred = true;
					smap->changed_blocks_for_merge.emplace(bpos_aligned);
				}
				continue;
			}
			blocks_processed.emplace(bpos_aligned);
			++processed;
			g_profiler->add("Server: World merge blocks", 1);
			stat_step.lights_count += stat_block.lights_count;
			stat_step.lights_used += stat_block.lights_used;

			if (!(cur_n % 10000)) {
				printstat();
			}

			const uint64_t delay = uint64_t(world_merge_throttle) +
								   (throttle_func ? throttle_func() : 0);
			if (delay)
				std::this_thread::sleep_for(std::chrono::milliseconds(delay));

#if !EXCEPTION_DEBUG
		} catch (const std::exception &e) {
			if (require_lighting_complete && !step) {
				retry_deferred = true;
				blocks_deferred.emplace(bpos_aligned);
				smap->changed_blocks_for_merge.emplace(bpos_aligned);
			}
			errorstream << "world merge" << ": exception: " << e.what() << "\n"
						<< stacktrace() << '\n';
		} catch (...) {
			if (require_lighting_complete && !step) {
				retry_deferred = true;
				blocks_deferred.emplace(bpos_aligned);
				smap->changed_blocks_for_merge.emplace(bpos_aligned);
			}
			errorstream << "world merge" << ": Unknown unhandled exception at "
						<< __PRETTY_FUNCTION__ << ":" << __LINE__ << '\n'
						<< stacktrace() << '\n';
#else
		} catch (int) { // nothing
#endif
		}
	}
	if (world_merge_load_all == 1) {
		blocks_todo.clear();
	} else {
		blocks_todo = blocks_processed;
	}

	printstat();
	if (!blocks_deferred.empty())
		infostream << "World merge step " << (short)step << " deferred "
				   << blocks_deferred.size() << " block groups for retry\n";

	return !processed;
}

bool WorldMerger::merge_list(std::unordered_set<v3bpos_t> &blocks_todo)
{
	std::lock_guard<std::mutex> lock(merge_mutex);
	for (block_step_t step = 0; step < FARMESH_STEP_MAX - 1; ++step) {
		if (merge_one_step(step, blocks_todo)) {
			// No work ready at this level ends this pass, not the merge thread.
			// Deferred blocks remain queued and will be retried on the next pass.
			return stop();
		}
	}
	return false;
}

bool WorldMerger::merge_all()
{
	std::unordered_set<v3bpos_t> blocks_todo;
	return merge_list(blocks_todo);
}

bool WorldMerger::merge_changed()
{
	std::unordered_set<v3bpos_t> blocks_todo;
	{
		std::lock_guard<std::mutex> lock(changed_blocks_mutex);
		blocks_todo.swap(changed_blocks_for_merge);
	}
	if (blocks_todo.empty())
		return false;
	return merge_list(blocks_todo);
}

bool WorldMerger::merge_server_diff(
		concurrent_unordered_set<v3bpos_t> &smap_changed_blocks_for_merge,
		size_t min_blocks)
{
	std::unordered_set<v3bpos_t> blocks_todo;
	{
		const auto lock = smap_changed_blocks_for_merge.lock_unique_rec();
		if (smap_changed_blocks_for_merge.empty() ||
				(!retry_deferred && smap_changed_blocks_for_merge.size() < min_blocks)) {
			return false;
		}

		// Transfer the hash table as well as its entries, so the emptied queue
		// releases its old bucket allocation when this batch finishes.
		blocks_todo.swap(static_cast<concurrent_unordered_set<v3bpos_t>::full_type &>(
				smap_changed_blocks_for_merge));
	}
	retry_deferred = false;
	return merge_list(blocks_todo);
}

bool WorldMerger::stop()
{
	if (stop_func)
		return stop_func();
	return false;
}

bool WorldMerger::add_changed(const v3bpos_t &bpos)
{
	std::unordered_set<v3bpos_t> blocks_todo;
	std::future<void> previous_async;
	{
		std::lock_guard<std::mutex> lock(changed_blocks_mutex);
		changed_blocks_for_merge.emplace(bpos);

		if (changed_blocks_for_merge.size() < 1000) {
			return false;
		}
		blocks_todo = std::move(changed_blocks_for_merge);
		changed_blocks_for_merge.clear();
		previous_async = std::move(last_async);
		last_async = std::async(
				std::launch::async, [this, previous = std::move(previous_async),
											copy = std::move(blocks_todo)]() mutable {
					if (previous.valid())
						previous.wait();
					merge_list(copy);
				});
	}
	return true;
}

void WorldMerger::init()
{
	m_map_compression_level =
			rangelim(g_settings->getS16("map_compression_level_disk"), -1, 9);
};
