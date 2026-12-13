// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "fm_far_node.h"
#include "mapblock.h"

namespace world_merge
{
class FarBlockEnclosure
{
public:
	explicit FarBlockEnclosure(bool aggressive) : aggressive(aggressive) {}

	void record(v3pos_t pos, const std::array<MapNode, 8> &samples, content_t selected,
			bool known, const NodeDefManager &ndef)
	{
		// A majority-solid coarse node can hide a narrow opening. In
		// conservative mode the source samples must all be opaque as well.
		const bool wall = known && isWall(selected, ndef) &&
						  (aggressive || std::all_of(samples.begin(), samples.end(),
												 [&](const MapNode &n) {
													 return n.getContent() == selected ||
															isWall(n.getContent(), ndef);
												 }));
		cells[index(pos)] = !known ? Unknown : wall ? Wall : Open;
		has_walls |= wall;
		has_open |= known && !wall;
	}

	void fillEnclosedCells(MapBlock &block)
	{
		if (!has_walls || !has_open)
			return;

		std::vector<size_t> queue;
		queue.reserve(MAP_BLOCKSIZE * MAP_BLOCKSIZE * MAP_BLOCKSIZE);
		for (pos_t z = 0; z < MAP_BLOCKSIZE; ++z)
			for (pos_t y = 0; y < MAP_BLOCKSIZE; ++y)
				for (pos_t x = 0; x < MAP_BLOCKSIZE; ++x) {
					const auto i = index({x, y, z});
					const bool boundary =
							x == 0 || y == 0 || z == 0 || x == MAP_BLOCKSIZE - 1 ||
							y == MAP_BLOCKSIZE - 1 || z == MAP_BLOCKSIZE - 1;
					if (cells[i] == Unknown || (boundary && cells[i] == Open)) {
						cells[i] = Outside;
						queue.push_back(i);
					}
				}
		for (size_t head = 0; head < queue.size(); ++head) {
			for (const auto offset : directions) {
				const auto next = queue[head] + offset;
				if (cells[next] == Open) {
					cells[next] = Outside;
					queue.push_back(next);
				}
			}
		}

		for (size_t i = 0; i < cells.size(); ++i) {
			if (cells[i] != Open)
				continue;
			// Every remaining component has a wall. Use one of its wall
			// materials as fill so the mesh has no faces inside the cavity.
			queue.clear();
			queue.push_back(i);
			cells[i] = Filled;
			has_fill = true;
			MapNode wall(CONTENT_IGNORE);
			for (size_t head = 0; head < queue.size(); ++head) {
				for (const auto offset : directions) {
					const auto next = queue[head] + offset;
					if (cells[next] == Wall && wall.getContent() == CONTENT_IGNORE)
						wall = block.getNodeNoLock(position(next));
					if (cells[next] == Open) {
						cells[next] = Filled;
						queue.push_back(next);
					}
				}
			}
			for (const auto cell : queue)
				block.setNodeNoLock(position(cell), wall, true);
		}
	}

	bool containsFilledLight(v3pos_t pos, v3bpos_t base, block_step_t far_step) const
	{
		if (!has_fill)
			return false;
		const int64_t stride = int64_t{1} << far_step;
		const int64_t span = MAP_BLOCKSIZE * stride;
		const int64_t x = int64_t(pos.X) - int64_t(base.X) * MAP_BLOCKSIZE;
		const int64_t y = int64_t(pos.Y) - int64_t(base.Y) * MAP_BLOCKSIZE;
		const int64_t z = int64_t(pos.Z) - int64_t(base.Z) * MAP_BLOCKSIZE;
		return x >= 0 && y >= 0 && z >= 0 && x < span && y < span && z < span &&
			   cells[index(
					   {static_cast<pos_t>(x / stride), static_cast<pos_t>(y / stride),
							   static_cast<pos_t>(z / stride)})] == Filled;
	}

private:
	enum Cell : uint8_t
	{
		Unknown,
		Open,
		Wall,
		Outside,
		Filled
	};
	static constexpr pos_t width = MAP_BLOCKSIZE + 2;
	static constexpr pos_t plane = width * width;
	static constexpr std::array<std::ptrdiff_t, 6> directions{
			1, -1, width, -width, plane, -plane};

	static bool isWall(content_t content, const NodeDefManager &ndef)
	{
		if (content == CONTENT_AIR)
			return false;
		const auto &features = ndef.get(content);
		const auto &lighting = ndef.getLightingFlags(content);
		if (features.drawtype != NDT_NORMAL || features.alpha != ALPHAMODE_OPAQUE ||
				features.liquid_type != LIQUID_NONE || lighting.light_propagates ||
				lighting.sunlight_propagates || lighting.light_source)
			return false;
		// Far mesh can replace tree and leaf samples when simplifying forests.
		const auto tree = features.groups.find("tree");
		return (tree == features.groups.end() || tree->second <= 0) &&
			   !farmesh::isLeaf(features);
	}

	static size_t index(v3pos_t pos)
	{
		return (pos.Z + 1) * plane + (pos.Y + 1) * width + pos.X + 1;
	}

	static v3pos_t position(size_t index)
	{
		return {static_cast<pos_t>(index % width - 1),
				static_cast<pos_t>(index / width % width - 1),
				static_cast<pos_t>(index / plane - 1)};
	}

	// Unknown padding keeps neighbour lookups inside the array.
	std::array<Cell, plane * width> cells{};
	const bool aggressive;
	bool has_walls = false;
	bool has_open = false;
	bool has_fill = false;
};
} // namespace world_merge
