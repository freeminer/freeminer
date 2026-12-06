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
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>
#include "database/database.h"
#include "fm_weather.h"
#include "fm_weather_simulation.h"
#include "irr_v3d.h"
#include "irrlichttypes.h"
#include "map.h"
#include "mapblock.h"
#include "profiler.h"
#include "nodedef.h"
#include "environment.h"
#include "emerge.h"
#include "mapgen/mg_biome.h"
#include "gamedef.h"
#include "reflowscan.h"
#include "server.h"
#include "server/ban.h"
#include "servermap.h"
#include "settings.h"
#include "util/directiontables.h"
#include "serverenvironment.h"
#include "voxelalgorithms.h"

inline u8 diminish_light(u8 light, float amount = 1)
{
	if (light == 0)
		return 0;
	if (amount < 1) {
		amount = myrand_range(0, 1) < amount;
	}
	if (light >= LIGHT_MAX)
		return LIGHT_MAX - amount;

	return light - amount;
}

/*
inline u8 diminish_light(u8 light, u8 distance)
{
	if (distance >= light)
		return 0;
	return light - distance;
}
*/

inline u8 undiminish_light(u8 light)
{
	// We don't know if light should undiminish from this particular 0.
	// Thus, keep it at 0.
	if (light == 0)
		return 0;
	if (light == LIGHT_MAX)
		return light;

	return light + 1;
}

const v3pos_t dirs6[6] = {
		{0, 0, 1},	// back
		{0, 1, 0},	// top
		{1, 0, 0},	// right
		{0, 0, -1}, // front
		{0, -1, 0}, // bottom
		{-1, 0, 0}, // left
};

/*
	Goes recursively through the neighbours of the node.

	Alters only transparent nodes.

	If the lighting of the neighbour is lower than the lighting of
	the node was (before changing it to 0 at the step before), the
	lighting of the neighbour is set to 0 and then the same stuff
	repeats for the neighbour.

	The ending nodes of the routine are stored in light_sources.
	This is useful when a light is removed. In such case, this
	routine can be called for the light node and then again for
	light_sources to re-light the area without the removed light.

	values of from_nodes are lighting values.
*/
void ServerMap::unspreadLight(enum LightBank bank, std::map<v3pos_t, u8> &from_nodes,
		std::set<v3pos_t> &light_sources, std::map<v3bpos_t, MapBlock *> &modified_blocks)
{
	auto *nodemgr = m_gamedef->ndef();

	if (from_nodes.empty())
		return;

	u32 blockchangecount = 0;

	std::map<v3pos_t, u8> unlighted_nodes;

	/*
		Initialize block cache
	*/
	v3bpos_t blockpos_last;
	MapBlock *block = NULL;
	// Cache this a bit, too
	bool block_checked_in_modified = false;

	for (auto j = from_nodes.begin(); j != from_nodes.end(); ++j) {
		auto pos = j->first;
		auto blockpos = getNodeBlockPos(pos);

		// Only fetch a new block if the block position has changed
		/*
				try{
		*/
		if (block == NULL || blockpos != blockpos_last) {
			block = getBlockNoCreateNoEx(blockpos);
			blockpos_last = blockpos;

			block_checked_in_modified = false;
			blockchangecount++;
		}
		/*
				}
				catch(InvalidPositionException &e)
				{
					continue;
				}
		*/

		if (!block)
			continue;

		// Calculate relative position in block
		// v3pos_t relpos = pos - blockpos_last * MAP_BLOCKSIZE;

		// Get node straight from the block
		// MapNode n = block->getNode(relpos);

		u8 oldlight = j->second;

		// Loop through 6 neighbors
		for (u16 i = 0; i < 6; i++) {
			// Get the position of the neighbor node
			v3pos_t n2pos = pos + dirs6[i];

			// Get the block where the node is located
			v3bpos_t blockpos;
			v3pos_t relpos;
			getNodeBlockPosWithOffset(n2pos, blockpos, relpos);

			// Only fetch a new block if the block position has changed
			/*
						try {
			*/
			if (block == NULL || blockpos != blockpos_last) {
				block = getBlockNoCreateNoEx(blockpos);

				if (!block)
					continue;

				blockpos_last = blockpos;

				block_checked_in_modified = false;
				blockchangecount++;
			}
			/*
						}
						catch(InvalidPositionException &e) {
							continue;
						}
			*/

			// Get node straight from the block
			bool is_valid_position;
			MapNode n2 = block->getNode(relpos, &is_valid_position);
			if (!is_valid_position)
				continue;
			const auto &f2 = nodemgr->getLightingFlags(n2);

			bool changed = false;

			// TODO: Optimize output by optimizing light_sources?

			/*
				If the neighbor is dimmer than what was specified
				as oldlight (the light of the previous node)
			*/
			if (n2.getLight(bank, f2) < oldlight) {
				/*
					And the neighbor is transparent and it has some light
				*/
				if (nodemgr->get(n2).light_propagates && n2.getLight(bank, f2) != 0) {
					/*
						Set light to 0 and add to queue
					*/

					u8 current_light = n2.getLight(bank, f2);
					n2.setLight(bank, 0, f2);
					block->setNode(relpos, n2);

					unlighted_nodes[n2pos] = current_light;
					changed = true;

					/*
						Remove from light_sources if it is there
						NOTE: This doesn't happen nearly at all
					*/
					/*if(light_sources.find(n2pos))
					{
						infostream<<"Removed from light_sources"<<std::endl;
						light_sources.remove(n2pos);
					}*/
				}

				/*// DEBUG
				if(light_sources.find(n2pos) != NULL)
					light_sources.remove(n2pos);*/
			} else {
				light_sources.insert(n2pos);
			}

			// Add to modified_blocks
			if (changed == true && block_checked_in_modified == false) {
				// If the block is not found in modified_blocks, add.
				/*
								if(modified_blocks.find(blockpos) ==
				   modified_blocks.end())
								{
				*/
				//++block->lighting_broken;
				block->setLightingComplete(0);

				modified_blocks[blockpos] = block;
				/*
								}
				*/
				block_checked_in_modified = true;
			}
		}
	}

	/*infostream<<"unspreadLight(): Changed block "
	<<blockchangecount<<" times"
	<<" for "<<from_nodes.size()<<" nodes"
	<<std::endl;*/

	if (!unlighted_nodes.empty())
		unspreadLight(bank, unlighted_nodes, light_sources, modified_blocks);
}

/*
	Lights neighbors of from_nodes, collects all them and then
	goes on recursively.
*/
void ServerMap::spreadLight(enum LightBank bank, std::set<v3pos_t> &from_nodes,
		std::map<v3bpos_t, MapBlock *> &modified_blocks, uint64_t end_ms)
{
	auto *nodemgr = m_gamedef->ndef();

	if (from_nodes.empty())
		return;

	u32 blockchangecount = 0;

	std::set<v3pos_t> lighted_nodes;

	/*
		Initialize block cache
	*/
	v3bpos_t blockpos_last;
	MapBlock *block = NULL;
	// Cache this a bit, too
	bool block_checked_in_modified = false;

	for (auto j = from_nodes.begin(); j != from_nodes.end(); ++j) {
		auto pos = *j;
		v3bpos_t blockpos;
		v3pos_t relpos;

		getNodeBlockPosWithOffset(pos, blockpos, relpos);

		// Only fetch a new block if the block position has changed
		if (block == NULL || blockpos != blockpos_last) {
#if !ENABLE_THREADS
			const auto lock = m_nothread_locker.try_lock_shared_rec();
			if (!lock->owns_lock())
				continue;
#endif
			block = getBlockNoCreateNoEx(blockpos);
			if (!block)
				continue;
			blockpos_last = blockpos;

			block_checked_in_modified = false;
			blockchangecount++;
		}

		// const auto lock = block->try_lock_unique_rec();
		// if (!lock->owns_lock())
		//	continue;

		// Get node straight from the block
		bool is_valid_position;
		MapNode n = block->getNode(relpos, &is_valid_position);
		if (n.getContent() == CONTENT_IGNORE)
			continue;
		const auto &f = nodemgr->getLightingFlags(n);

		u8 oldlight = is_valid_position ? n.getLight(bank, f) : 0;
		u8 newlight = diminish_light(oldlight);

		// Loop through 6 neighbors
		for (u16 i = 0; i < 6; i++) {
			// Get the position of the neighbor node
			v3pos_t n2pos = pos + dirs6[i];

			// Get the block where the node is located
			v3bpos_t blockpos;
			v3pos_t relpos;
			getNodeBlockPosWithOffset(n2pos, blockpos, relpos);

			// Only fetch a new block if the block position has changed
			// try {
			if (block == NULL || blockpos != blockpos_last) {
				block = getBlockNoCreateNoEx(blockpos);
				if (!block)
					continue;
				blockpos_last = blockpos;

				block_checked_in_modified = false;
				blockchangecount++;
			}
			/*
						}
						catch(InvalidPositionException &e) {
							continue;
						}
			*/

			// Get node straight from the block
			MapNode n2 = block->getNode(relpos, &is_valid_position);
			if (!is_valid_position)
				continue;
			const auto &f2 = nodemgr->getLightingFlags(n);

			bool changed = false;
			/*
				If the neighbor is brighter than the current node,
				add to list (it will light up this node on its turn)
			*/
			if (n2.getLight(bank, f2) > undiminish_light(oldlight)) {
				lighted_nodes.insert(n2pos);
				changed = true;
			}
			/*
				If the neighbor is dimmer than how much light this node
				would spread on it, add to list
			*/
			if (n2.getLight(bank, f2) < newlight) {
				if (nodemgr->get(n2).light_propagates) {
					n2.setLight(bank, newlight, f2);
					block->setNode(relpos, n2);
					lighted_nodes.insert(n2pos);
					changed = true;
				}
			}

			// Add to modified_blocks
			if (changed == true && block_checked_in_modified == false) {
				// If the block is not found in modified_blocks, add.
				/*
								if(modified_blocks.find(blockpos) ==
				   modified_blocks.end())
								{
				*/
				modified_blocks[blockpos] = block;
				/*
								}
				*/
				block_checked_in_modified = true;
			}
		}
	}

	/*infostream<<"spreadLight(): Changed block "
			<<blockchangecount<<" times"
			<<" for "<<from_nodes.size()<<" nodes"
			<<std::endl;*/

	if (end_ms && porting::getTimeMs() > end_ms) {
		return;
	}

	if (!lighted_nodes.empty()) {
		/*
																   infostream<<"spreadLight(): recursive("<<recursive<<"): changed="
															  <<blockchangecount
																	   <<" from="<<from_nodes.size()
																	   <<" lighted="<<lighted_nodes.size()
																	   <<" modifiedB="<<modified_blocks.size()
																	   <<std::endl;
														   */
		spreadLight(bank, lighted_nodes, modified_blocks, end_ms);
	}
}

u32 ServerMap::updateLighting(concurrent_map<v3pos_t, MapBlock *> &a_blocks,
		std::map<v3pos_t, MapBlock *> &modified_blocks, unsigned int max_cycle_ms)
{
	lighting_map_t lighting_mblocks;
	for (auto &i : a_blocks)
		lighting_mblocks[i.first] = 0;
	unordered_map_v3pos<int> processed;
	return updateLighting(lighting_mblocks, processed, max_cycle_ms);
}

#if OLD_
u32 ServerMap::updateLighting(lighting_map_t &a_blocks,
		unordered_map_v3pos<int> &processed, unsigned int max_cycle_ms)
{
	std::map<v3pos_t, MapBlock *> modified_blocks;

	auto *nodemgr = m_gamedef->ndef();

	int ret = 0;
	int loopcount = 0;

	TimeTaker timer("updateLighting");

	// For debugging
	// bool debug=true;
	// u32 count_was = modified_blocks.size();

	// std::unordered_set<v3POS, v3posHash, v3posEqual> light_sources;
	// std::unordered_map<v3POS, u8, v3posHash, v3posEqual> unlight_from_day,
	// unlight_from_night;
	std::set<v3pos_t> light_sources;
	std::map<v3pos_t, u8> unlight_from_day, unlight_from_night;
	// unordered_map_v3pos<int> processed;

	int num_bottom_invalid = 0;

	// MutexAutoLock lock2(m_update_lighting_mutex);

	MAP_NOTHREAD_LOCK(this);

	{
		// TimeTaker t("updateLighting: first stuff");

		const auto end_ms = porting::getTimeMs() + max_cycle_ms;
		for (auto i = a_blocks.begin(); i != a_blocks.end();) {

			// processed[i->first] = //1000000;
			// infostream<<"Light: start col if=" << i->first << std::endl;
			auto block = getBlockNoCreateNoEx(i->first);

			for (;;) {
				// Don't bother with dummy blocks.
				if (!block || !block->isGenerated()) {
					i = a_blocks.erase(i);
					goto ablocks_end;
				}
				const auto lock = block->try_lock_unique_rec();
				if (!lock->owns_lock()) {
					break; // may cause dark areas
				}
				v3pos_t pos = block->getPos();
				// if (processed.count(pos)) infostream<<"Light: test pos" << pos << "
				// pps="<<processed[pos] << " >= if="<< i->first.Y <<std::endl;

				if (processed.count(pos) && processed[pos] >= i->first.Y) {
					// infostream<<"Light: skipping pos" << pos << " pps="<<processed[pos]
					// << " >= if="<< i->first.Y <<std::endl;
					break;
				}
				++loopcount;
				processed[pos] = i->first.Y;
				v3pos_t posnodes = block->getPosRelative();
				// modified_blocks[pos] = block;

				block->setLightingExpired(true);
				block->setLightingComplete(0);
				//++block->lighting_broken;

				/*
					Clear all light from block
				*/
				for (s16 z = 0; z < MAP_BLOCKSIZE; z++)
					for (s16 x = 0; x < MAP_BLOCKSIZE; x++)
						for (s16 y = 0; y < MAP_BLOCKSIZE; y++) {
							v3pos_t p(x, y, z);
							bool is_valid_position;
							MapNode n = block->getNode(p, &is_valid_position);
							if (!is_valid_position) {
								/* This would happen when dealing with a
								   dummy block.
								*/
								infostream << "updateLighting(): "
											  "InvalidPositionException"
										   << std::endl;
								continue;
							}
							const auto &f = nodemgr->getLightingFlags(n);

							u8 oldlight_day = n.getLight(LIGHTBANK_DAY, f);
							u8 oldlight_night = n.getLight(LIGHTBANK_NIGHT, f);
							n.setLight(LIGHTBANK_DAY, 0, f);
							n.setLight(LIGHTBANK_NIGHT, 0, f);
							block->setNode(p, n);

							// If node sources light, add to list
							// u8 source = nodemgr->get(n).light_source;
							if (nodemgr->get(n).light_source)
								light_sources.insert(p + posnodes);

							v3pos_t p_map = p + posnodes;
							// Collect borders for unlighting
							if (x == 0 || x == MAP_BLOCKSIZE - 1 || y == 0 ||
									y == MAP_BLOCKSIZE - 1 || z == 0 ||
									z == MAP_BLOCKSIZE - 1) {
								if (oldlight_day)
									unlight_from_day[p_map] = oldlight_day;
								if (oldlight_night)
									unlight_from_night[p_map] = oldlight_night;
							}
						}

				lock->unlock();

				bool bottom_valid = propagateSunlight(pos, light_sources);

				if (!bottom_valid)
					num_bottom_invalid++;

				pos.Y--;
				block = getBlockNoCreateNoEx(pos);
			}

			// magic for erase:
			++i;
		ablocks_end:

			if (porting::getTimeMs() > end_ms) {
				++ret;
				break;
			}
		}
	}

	{
		// TimeTaker timer("updateLighting: unspreadLight");
		unspreadLight(LIGHTBANK_DAY, unlight_from_day, light_sources, modified_blocks);
		unspreadLight(
				LIGHTBANK_NIGHT, unlight_from_night, light_sources, modified_blocks);
	}

	{
		// TimeTaker timer("updateLighting: spreadLight");
		spreadLight(LIGHTBANK_DAY, light_sources, modified_blocks,
				porting::getTimeMs() + max_cycle_ms * 10);
		spreadLight(LIGHTBANK_NIGHT, light_sources, modified_blocks,
				porting::getTimeMs() + max_cycle_ms * 10);
	}

	// infostream<<"light: processed="<<processed.size()<< " loopcount="<<loopcount<< "
	// ablocks_bef="<<a_blocks.size();

	for (auto &i : modified_blocks) {
		// a_blocks.erase(i.first);
		processed[i.first] = 1;
	}
	for (auto &i : processed) {
		a_blocks.erase(i.first);
		MapBlock *block = getBlockNoCreateNoEx(i.first);
		if (!block)
			continue;
		block->setLightingExpired(false);
		block->setLightingComplete(0xFFFF);
		// block->lighting_broken = 0;
	}
	// infostream<< " ablocks_aft="<<a_blocks.size()<<std::endl;
	g_profiler->add("Server: light blocks", loopcount);

	return ret;
}
#endif

u32 ServerMap::updateLighting(lighting_map_t &a_blocks,
		unordered_map_v3pos<int> &processed, unsigned int max_cycle_ms, bool load_blocks)
{
	std::map<v3pos_t, MapBlock *> modified_blocks;

	int ret = 0;
	int loopcount = 0;

	TimeTaker timer("updateLighting");
	const auto end_ms = max_cycle_ms ? porting::getTimeMs() + max_cycle_ms : 0;

	for (auto i = a_blocks.begin(); i != a_blocks.end();) {
		auto *block = getBlockNoCreateNoEx(i->first);
		MapBlockPtr loaded_block;
		if (!block && load_blocks) {
			loaded_block = loadBlock(i->first);
			block = loaded_block.get();
		}
		if (!block) {
			i = a_blocks.erase(i);
			continue;
		}
		if (!voxalgo::repair_block_light(this, block, &modified_blocks)) {
			processed[block->getPos()] = block->getPos().Y;
		} else {
			modified_blocks.erase(block->getPos());
		}
		++loopcount;
		++i;
		if (end_ms && porting::getTimeMs() > end_ms)
			break;
	}

	for (const auto &i : modified_blocks) {
		a_blocks.erase(i.first);
	}
	for (const auto &i : processed) {
		a_blocks.erase(i.first);
	}
	g_profiler->add("Server: light blocks", loopcount);

	return ret;
}

const v3pos_t g_4dirs[4] = {
		// +right, +top, +back
		{0, 0, 1},	// back
		{1, 0, 0},	// right
		{0, 0, -1}, // front
		{-1, 0, 0}, // left
};

bool ServerMap::propagateSunlight(
		const v3bpos_t &pos, std::set<v3pos_t> &light_sources, bool remove_light)
{
	MapBlock *block = getBlockNoCreateNoEx(pos);

	// const auto lock = block->lock_unique_rec(); //no: in block_below_is_valid getnode outside
	// block

	auto *nodemgr = m_gamedef->ndef();

	// Whether the sunlight at the top of the bottom block is valid
	bool block_below_is_valid = true;

	static thread_local const bool light_ambient = g_settings->getBool("light_ambient");

	const v3pos_t pos_relative = block->getPosRelative();

	for (s16 x = 0; x < MAP_BLOCKSIZE; ++x) {
		for (s16 z = 0; z < MAP_BLOCKSIZE; ++z) {
			bool no_sunlight = false;

			// Check if node above block has sunlight

			MapNode n = getNode(pos_relative + v3pos_t(x, MAP_BLOCKSIZE, z));
			const auto &f = nodemgr->getLightingFlags(n);

			if (n) {
				if (n.getLight(LIGHTBANK_DAY, f) != LIGHT_SUN && !light_ambient) {
					no_sunlight = true;
				}
			} else {

				// NOTE: This makes over-ground roofed places sunlighted
				// Assume sunlight, unless is_underground==true
				if (block->getIsUnderground()) {
					no_sunlight = true;
				} else {
					MapNode n = block->getNode(v3pos_t(x, MAP_BLOCKSIZE - 1, z));
					if (n && nodemgr->get(n).sunlight_propagates == false)
						no_sunlight = true;
				}
				// NOTE: As of now, this just would make everything dark.
				// No sunlight here
				// no_sunlight = true;
			}

			s16 y = MAP_BLOCKSIZE - 1;

			// This makes difference to diminishing in water.
			// bool stopped_to_solid_object = false;

			u8 current_light = no_sunlight ? 0 : LIGHT_SUN;

			if (no_sunlight && !remove_light)
				for (const auto &dir : g_4dirs) {
					const auto n =
							getNode(pos_relative + v3pos_t(x, MAP_BLOCKSIZE, z) + dir);
					const auto &f = nodemgr->getLightingFlags(n);

					if (n.getLight(LIGHTBANK_DAY, f) == LIGHT_SUN) {
						current_light = LIGHT_SUN;
						break;
					}
				}

			for (; y >= 0; --y) {
				v3pos_t pos(x, y, z);
				MapNode n = block->getNode(pos);
				const auto &f = nodemgr->getLightingFlags(n);

				const auto &ndef = nodemgr->get(n);
				if (current_light == 0) {
					//break;
					// Do nothing
				} else if (current_light == LIGHT_SUN && ndef.sunlight_propagates) {
					// Do nothing: Sunlight is continued
				} else if (ndef.light_propagates == false) {
					// A solid object is on the way.
					// stopped_to_solid_object = true;

					// Light stops.
					current_light = 0;
				} else {
					// Diminish light
					current_light =
							diminish_light(current_light, ndef.light_vertical_dimnish);
				}

				u8 old_light = n.getLight(LIGHTBANK_DAY, f);

				if (current_light > old_light || remove_light) {
					n.setLight(LIGHTBANK_DAY, current_light, f);
					block->setNode(pos, n);
				}

				if (diminish_light(current_light) != 0) {
					light_sources.insert(pos_relative + pos);
				}
			}

			// Whether or not the block below should see LIGHT_SUN
			bool sunlight_should_go_down = (current_light == LIGHT_SUN);

			/*
				If the block below hasn't already been marked invalid:

				Check if the node below the block has proper sunlight at top.
				If not, the block below is invalid.

				Ignore non-transparent nodes as they always have no light
			*/

			if (block_below_is_valid) {
				MapNode n = getNode(pos_relative + v3pos_t(x, -1, z));
				const auto &f = nodemgr->getLightingFlags(n);

				if (n) {
					if (nodemgr->get(n).light_propagates) {
						if (n.getLight(LIGHTBANK_DAY, f) == LIGHT_SUN &&
								sunlight_should_go_down == false)
							block_below_is_valid = false;
						else if (n.getLight(LIGHTBANK_DAY, f) != LIGHT_SUN &&
								 sunlight_should_go_down == true)
							block_below_is_valid = false;
					}
				} else {
					// Just no block below, no need to panic.
				}
			}
		}
	}

	return block_below_is_valid;
}
//#endif

void ServerMap::lighting_modified_add(const v3bpos_t &pos, int range)
{
	MutexAutoLock lock(m_lighting_modified_mutex);
	if (m_lighting_modified_blocks.contains(pos)) {
		const auto old_range = m_lighting_modified_blocks[pos];
		if (old_range <= range)
			return;
		m_lighting_modified_blocks_range[old_range].erase(pos);
	}
	m_lighting_modified_blocks[pos] = range;
	m_lighting_modified_blocks_range[range][pos] = range;
};

bool ServerMap::lighting_merge_add(const v3bpos_t &pos, bool needs_repair)
{
	MutexAutoLock lock(m_lighting_modified_mutex);
	if (m_lighting_merge_fallback.contains(pos))
		return false;
	if (m_lighting_merge_pending.contains(pos) || m_lighting_merge_active.contains(pos))
		return true;
	if (!needs_repair)
		return false;
	// A large deferred merge must not replace one unbounded queue with another.
	if (m_lighting_merge_pending.size() + m_lighting_merge_active.size() >= 4096)
		return true; // Keep the merge deferred until there is room to queue it.
	m_lighting_merge_pending.emplace(pos, 0);
	m_lighting_merge_order.push_back(pos);
	return true;
}

void ServerMap::lighting_merge_done(const v3bpos_t &pos)
{
	MutexAutoLock lock(m_lighting_modified_mutex);
	m_lighting_merge_fallback.erase(pos);
}

unsigned int ServerMap::updateLightingMergeQueue(
		unsigned int max_cycle_ms, int &loopcount)
{
	const auto start = porting::getTimeMs();
	unsigned int repaired = 0;
	for (;;) {
		v3bpos_t pos;
		unsigned failures = 0;
		{
			MutexAutoLock lock(m_lighting_modified_mutex);
			if (m_lighting_merge_order.empty())
				break;
			pos = m_lighting_merge_order.front();
			m_lighting_merge_order.pop_front();
			const auto it = m_lighting_merge_pending.find(pos);
			failures = it->second;
			m_lighting_merge_active.emplace(pos);
			m_lighting_merge_pending.erase(it);
		}

		bool success = false;
		try {
			auto block = getBlock(pos);
			if (!block)
				block = loadBlock(pos);
			if (!block || !block->isGenerated()) {
				// The source disappeared; the merger will recheck the position.
				changed_blocks_for_merge.emplace(pos);
				success = true;
			} else {
				std::map<v3bpos_t, MapBlock *> modified;
				if (!voxalgo::repair_block_light(this, block.get(), &modified)) {
					// Completion flags do not themselves mark blocks dirty. Persist the
					// repaired source even if it has meanwhile left the live map.
					success = saveBlock(block.get());
					for (const auto &[changed_pos, ignored] : modified) {
						changed_blocks_for_merge.emplace(changed_pos);
						if (changed_pos == pos)
							continue;
						auto changed = getBlock(changed_pos);
						if (!changed || !saveBlock(changed.get()))
							success = false;
					}
				}
			}
		} catch (const std::exception &e) {
			errorstream << "World merge lighting repair at " << pos << ": " << e.what()
						<< '\n';
		} catch (...) {
			errorstream << "World merge lighting repair at " << pos << " failed\n";
		}
		bool fallback = false;
		{
			MutexAutoLock lock(m_lighting_modified_mutex);
			m_lighting_merge_active.erase(pos);
			if (!success && ++failures >= 3) {
				m_lighting_merge_fallback.emplace(pos);
				fallback = true;
			} else if (!success) {
				m_lighting_merge_pending.emplace(pos, failures);
				m_lighting_merge_order.push_back(pos);
			}
		}
		if (fallback) {
			warningstream << "World merge: lighting repair failed 3 times at " << pos
						  << "; merging with current lighting\n";
			changed_blocks_for_merge.emplace(pos);
		}
		++loopcount;
		if (!success && !fallback)
			break; // Retry on a later lighting step without spinning on a locked block.
		++repaired;
		if (porting::getTimeMs() - start >= max_cycle_ms)
			break;
	}
	return repaired;
}

unsigned int ServerMap::updateLightingQueue(
		unsigned int max_cycle_ms, int &loopcount, bool load_blocks)
{
	const auto started = porting::getTimeMs();
	const auto initial_loopcount = loopcount;
	thread_local static size_t rare{};
	const bool log_info = !(rare++ % 1000);
	size_t queued_blocks = 0, queued_ranges = 0;
	unsigned int ret = updateLightingMergeQueue(std::min(max_cycle_ms, 1000u), loopcount);
	const auto end_ms = porting::getTimeMs() + max_cycle_ms;
	unordered_map_v3pos<int> processed;
	for (;;) {
		lighting_map_t blocks;
		int range = 5;
		{
			MutexAutoLock lock(m_lighting_modified_mutex);
			auto r = m_lighting_modified_blocks_range.begin();
			if (r == m_lighting_modified_blocks_range.end())
				break;
			++loopcount;
			range = r->first;
			blocks = r->second;
			// infostream <<" go light range="<< r->first << " size="<<blocks.size()<< " ranges="<<m_lighting_modified_blocks_range.size()<<" total blk"<<m_lighting_modified_blocks.size()<< std::endl;
			m_lighting_modified_blocks_range.erase(r);
			for (const auto &i : blocks)
				m_lighting_modified_blocks.erase(i.first);
		}
		ret += updateLighting(blocks, processed, max_cycle_ms, load_blocks);

		{
			MutexAutoLock lock(m_lighting_modified_mutex);
			for (auto &i : blocks) {
				m_lighting_modified_blocks_range[range][i.first] = i.second;
				m_lighting_modified_blocks[i.first] = i.second;
			}
		}
		// infostream << " ok light range=" << range << " retbacksize=" << blocks.size()
		// << " ret="<< ret << " processed="<<processed.size()<< std::endl;
		if (porting::getTimeMs() > end_ms)
			break;
	}

	{
		MutexAutoLock lock(m_lighting_modified_mutex);
		for (const auto &i : processed) {
			if (m_lighting_modified_blocks.contains(i.first)) {
				m_lighting_modified_blocks_range[m_lighting_modified_blocks[i.first]]
						.erase(i.first);
				m_lighting_modified_blocks.erase(i.first);
			}
		}
	}

	if (log_info) {
		{
			MutexAutoLock lock(m_lighting_modified_mutex);
			queued_blocks = m_lighting_modified_blocks.size();
			queued_ranges = m_lighting_modified_blocks_range.size();
		}
		infostream << "ServerMap::updateLightingQueue: result=" << ret
				   << " processed_blocks=" << processed.size()
				   << " batches=" << loopcount - initial_loopcount
				   << " queue=" << queued_blocks << " ranges=" << queued_ranges
				   << " load_blocks=" << load_blocks << " budget=" << max_cycle_ms
				   << "ms time=" << porting::getTimeMs() - started << "ms" << std::endl;
	}

	return ret;
}

void ServerMap::drainLightingQueue()
{
	{
		const auto lock = m_blocks.lock_shared_rec();
		for (const auto &[pos, block] : m_blocks)
			if (block && block->isGenerated() && !block->isAir() &&
					!block->getLightingComplete()
					//&& block->getLightingComplete() != 0xffff
			)
				lighting_modified_add(pos);
	}

	size_t pending;
	{
		MutexAutoLock lock(m_lighting_modified_mutex);
		pending = m_lighting_modified_blocks.size();
	}
	if (!pending)
		return;

	actionstream << "ServerMap: Draining lighting queue: " << pending << " blocks"
				 << std::endl;
	const auto started = porting::getTimeMs();
	auto last_log = started;
	for (;;) {
		int loopcount = 0;
		updateLightingQueue(1000, loopcount, true);
		{
			MutexAutoLock lock(m_lighting_modified_mutex);
			pending = m_lighting_modified_blocks.size();
		}
		if (!pending)
			break;
		const auto now = porting::getTimeMs();
		if (now - last_log >= 10000) {
			actionstream << "ServerMap: Lighting queue drain: " << pending
						 << " blocks remaining" << std::endl;
			last_log = now;
		}
	}
	actionstream << "ServerMap: Lighting queue drained in "
				 << (porting::getTimeMs() - started) / 1000 << "s" << std::endl;
}
