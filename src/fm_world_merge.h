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

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>
#include "servermap.h"
#include "mapblock.h"

class Server;
class MapDatabase;
class NodeDefManager;

namespace world_merge
{
// Extra delay is bounded so player load never stops merge progress.
constexpr uint32_t playerThrottleMs(
		uint32_t players, uint32_t free_players, uint32_t per_player_ms)
{
	const uint64_t delay =
			uint64_t(players > free_players ? players - free_players : 0) * per_player_ms;
	return delay > 1000 ? 1000 : static_cast<uint32_t>(delay);
}
// Select the representative sample for a 2x2x2 far node. Occupancy is decided
// independently from material so a preferred solid sample cannot outweigh an
// otherwise empty cell.
// When exposure data is available, an upper node bordering transparent
// space represents the visible surface material of an otherwise solid cell.
// With node definitions, transparent cover yields to opaque structural material
// in the same occupied cell. Cover still counts for occupancy and survives alone.
std::optional<size_t> selectFarNodeIndex(const std::array<MapNode, 8> &samples,
		const std::array<bool, 8> *exposed = nullptr,
		const NodeDefManager *ndef = nullptr);

// Reduce a complete parent block's lights for the destination far step. Each
// world-aligned region keeps up to eight original lights, so sparse regions
// survive every level and dense regions have a bounded point density.
MapBlock::light_points_t reduceFarLightPoints(
		const MapBlock::light_points_t &lights, block_step_t far_step);
}

class WorldMerger
{
public:
	std::function<bool(void)> stop_func;
	std::function<uint32_t(void)> throttle_func;
	std::function<uint32_t(void)> get_time_func;
	std::function<void(const MapBlockPtr &, block_step_t)> far_block_ready_func;
	// Return false only when the block may be merged after repeated repair failures.
	std::function<bool(const v3bpos_t &, bool)> request_lighting_func;
	std::function<void(const v3bpos_t &)> finish_lighting_func;

	uint32_t world_merge_throttle{};
	uint32_t world_merge_max_clients{};
	int16_t world_merge_load_all{}; // -1 : auto;  0 : disable;   1 : force
	uint32_t farlights{0};
	const bool aggressive_enclosure{useAggressiveEnclosure()};
	bool partial{};
	bool require_lighting_complete{};
	bool retry_deferred{};
	uint32_t lazy_up{};
	const NodeDefManager *const ndef{};
	Map *const smap{};
	ServerMap::far_dbases_t &far_dbases;
	std::unordered_set<v3bpos_t> changed_blocks_for_merge;
	int16_t m_map_compression_level{7};
	const std::shared_ptr<MapDatabase> dbase{};
	std::string save_dir;
	std::future<void> last_async;
	std::mutex changed_blocks_mutex;
	std::mutex merge_mutex;
	~WorldMerger();
	void init();
	bool stop();

	struct one_block_stat_t
	{
		size_t lights_count{};
		size_t lights_used{};
		bool deferred{};
	};

	one_block_stat_t merge_one_block(MapDatabase *dbase, MapDatabase *dbase_up,
			const v3bpos_t &bpos_aligned, block_step_t step);
	bool merge_one_step(block_step_t step, std::unordered_set<v3bpos_t> &blocks_todo);
	bool merge_list(std::unordered_set<v3bpos_t> &blocks_todo);
	bool merge_all();
	bool merge_changed();
	bool merge_server_diff(
			concurrent_unordered_set<v3bpos_t> &smap_changed_blocks_for_merge,
			size_t min_blocks = 1);
	bool add_changed(const v3bpos_t &bpos);

private:
	static bool useAggressiveEnclosure();
};
