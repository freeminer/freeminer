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

#if HAVE_THREAD_LOCAL
namespace
{
thread_local MapBlockPtr block_cache{};
thread_local v3bpos_t block_cache_p;
}
#endif

std::atomic_uint ServerMap::time_life{};

// TODO: REMOVE THIS func and use Map::getBlock
MapBlockPtr Map::getBlock(v3bpos_t p, bool trylock, bool nocache)
{

#ifndef NDEBUG
	ScopeProfiler sp(g_profiler, "Map: getBlock");
#endif

#if !ENABLE_THREADS
	nocache = true; // very dirty hack. fix and remove. Also compare speed: no cache and
					// cache with lock
#endif

	if (!nocache) {
#if ENABLE_THREADS && !HAVE_THREAD_LOCAL
		const auto lock = maybe_shared_lock(m_block_cache_mutex, try_to_lock);
		if (lock.owns_lock())
#endif
			if (block_cache && p == block_cache_p) {
#ifndef NDEBUG
				g_profiler->add("Map: getBlock cache hit", 1);
#endif
				return block_cache;
			}
	}

	MapBlockPtr block;
	{
		const auto lock =
				trylock ? m_blocks.try_lock_shared_rec() : m_blocks.lock_shared_rec();
		if (!lock->owns_lock())
			return nullptr;
		const auto &n = m_blocks.find(p);
		if (n == m_blocks.end())
			return nullptr;
		block = n->second;
	}

	if (!nocache) {
#if ENABLE_THREADS && !HAVE_THREAD_LOCAL
		const auto lock = unique_lock(m_block_cache_mutex, try_to_lock);
		if (lock.owns_lock())
#endif
		{
			block_cache_p = p;
			block_cache = block;
		}
	}

	return block;
}

MapBlock *Map::getBlockNoCreateNoEx(v3pos_t p, bool trylock, bool nocache)
{
	return getBlock(p, trylock, nocache).get();
}

void Map::getBlockCacheFlush()
{
#if ENABLE_THREADS && !HAVE_THREAD_LOCAL
	const auto lock = unique_lock(m_block_cache_mutex);
#endif
	block_cache = nullptr;
}

MapBlockPtr Map::createBlankBlockNoInsert(const v3pos_t &p)
{
	const auto block = std::make_shared<MapBlock>(p, m_gamedef);
	return block;
}

MapBlockPtr Map::createBlankBlock(const v3pos_t &p)
{
	m_db_miss.erase(p);

	const auto lock = m_blocks.lock_unique_rec();

	auto block = getBlock(p, false, true);
	if (block != NULL) {
		infostream << "Block already created p=" << block->getPos() << std::endl;
		return block;
	}

	block = createBlankBlockNoInsert(p);

	m_blocks.insert_or_assign(p, block);

	return block;
}

bool Map::insertBlock(MapBlockPtr block)
{
	auto block_p = block->getPos();

	m_db_miss.erase(block_p);

	const auto lock = m_blocks.lock_unique_rec();

	auto block2 = getBlock(block_p, false, true);
	if (block2) {
		verbosestream << "Block already exists " << block_p << std::endl;
		return false;
	}

	// Insert into container
	m_blocks.insert_or_assign(block_p, block);
	return true;
}

MapBlockPtr ServerMap::createBlock(v3bpos_t p)
{
	if (const auto block = getBlock(p, false, true)) {
		return block;
	}
	return createBlankBlock(p);
}

/*
bool Map::eraseBlock(v3pos_t blockpos)
{
	auto block = getBlockNoCreateNoEx(blockpos);
	if (!block)
		return false;
	eraseBlock(block);
	return true;
}
*/

void Map::eraseBlock(const MapBlockPtr block)
{
	const auto block_p = block->getPos();
	(*m_blocks_delete)[block] = 1;
	m_blocks.erase(block_p);
#if ENABLE_THREADS && !HAVE_THREAD_LOCAL
	const auto lock = unique_lock(m_block_cache_mutex);
#endif
	block_cache = nullptr;
}

MapNode Map::getNodeTry(const v3pos_t &p)
{
#ifndef NDEBUG
	ScopeProfiler sp(g_profiler, "Map: getNodeTry");
#endif
	auto blockpos = getNodeBlockPos(p);
	auto block = getBlockNoCreateNoEx(blockpos, true);
	if (!block) {
		return {CONTENT_IGNORE};
	}
	auto relpos = p - blockpos * MAP_BLOCKSIZE;
	return block->getNodeRef(relpos);
}

MapNode &Map::getNodeRef(const v3pos_t &p)
{
#ifndef NDEBUG
	ScopeProfiler sp(g_profiler, "Map: getNodeTry");
#endif
	auto blockpos = getNodeBlockPos(p);
	auto block = getBlockNoCreateNoEx(blockpos, true);
	if (!block) {
		static thread_local MapNode dummy{CONTENT_IGNORE};
		return dummy;
	}
	auto relpos = p - blockpos * MAP_BLOCKSIZE;
	return block->getNodeRef(relpos);
}

/*
MapNode Map::getNodeLog(v3POS p){
	auto blockpos = getNodeBlockPos(p);
	auto block = getBlockNoCreateNoEx(blockpos);
	v3POS relpos = p - blockpos*MAP_BLOCKSIZE;
	auto node = block->getNodeNoEx(relpos);
	infostream<<"getNodeLog("<<p<<") blockpos="<<blockpos<<" block="<<block<<"
relpos="<<relpos<<" n="<<node<<std::endl; return node;
}
*/

/*
MapNode Map::getNodeNoLock(v3POS p) //dont use
{
	v3POS blockpos = getNodeBlockPos(p);
	MapBlock *block = getBlockNoCreateNoEx(blockpos);
	if(block == NULL)
		return MapNode(CONTENT_IGNORE);
	return block->getNodeNoLock(p - blockpos*MAP_BLOCKSIZE);
}
*/

int ServerMap::getSurface(const v3pos_t &basepos, int searchup, bool walkable_only)
{

	pos_t max = MYMIN(searchup + basepos.Y, 0x7FFF);

	MapNode last_node = getNode(basepos);
	MapNode node = last_node;
	v3pos_t runpos = basepos;
	auto *nodemgr = m_gamedef->ndef();

	bool last_was_walkable = nodemgr->get(node).walkable;

	while ((runpos.Y < max) && (node.param0 != CONTENT_AIR)) {
		runpos.Y += 1;
		last_node = node;
		node = getNode(runpos);

		if (!walkable_only) {
			if ((last_node.param0 != CONTENT_AIR) &&
					(last_node.param0 != CONTENT_IGNORE) &&
					(node.param0 == CONTENT_AIR)) {
				return runpos.Y;
			}
		} else {
			bool is_walkable = nodemgr->get(node).walkable;

			if (last_was_walkable && (!is_walkable)) {
				return runpos.Y;
			}
			last_was_walkable = is_walkable;
		}
	}

	return basepos.Y - 1;
}

/*NodeDefManager* Map::getNodeDefManager() {
	return m_gamedef->ndef();
}*/

void Map::copy_27_blocks_to_vm(MapBlock *block, VoxelManipulator &vmanip)
{

	v3pos_t blockpos = block->getPos();
	v3pos_t blockpos_nodes = blockpos * MAP_BLOCKSIZE;

	// Allocate this block + neighbors
	vmanip.clear();
	VoxelArea voxel_area(blockpos_nodes - v3pos_t(1, 1, 1) * MAP_BLOCKSIZE,
			blockpos_nodes + v3pos_t(1, 1, 1) * MAP_BLOCKSIZE * 2 - v3pos_t(1, 1, 1));
	vmanip.addArea(voxel_area);

	block->copyTo(vmanip);

	for (u16 i = 0; i < 26; i++) {
		v3pos_t bp = blockpos + g_26dirs[i];
		auto b = getBlockNoCreateNoEx(bp);
		if (b)
			b->copyTo(vmanip);
	}
}

u32 Map::timerUpdate(float uptime, float unload_timeout, s32 max_loaded_blocks,
		std::vector<v3bpos_t> *unloaded_blocks, unsigned int max_cycle_ms)
{
	bool save_before_unloading = maySaveBlocks();

	// Profile modified reasons
	Profiler modprofiler;

	if (porting::getTimeMs() > m_blocks_delete_time) {
		m_blocks_delete = (m_blocks_delete == &m_blocks_delete_1 ? &m_blocks_delete_2
																 : &m_blocks_delete_1);
		if (!m_blocks_delete->empty())
			verbosestream << "Deleting blocks=" << m_blocks_delete->size() << std::endl;
		m_blocks_delete->clear();
		getBlockCacheFlush();
		const thread_local static auto block_delete_time =
				g_settings->getS16("block_delete_time");
		m_blocks_delete_time = porting::getTimeMs() + block_delete_time * 1000;
	}

	u32 deleted_blocks_count = 0;
	u32 saved_blocks_count = 0;
	u32 block_count_all = 0;

	u32 n = 0, calls = 0;
	const auto end_ms = porting::getTimeMs() + max_cycle_ms;

	std::vector<MapBlockPtr> blocks_delete;
	int save_started = 0;
	{
		const auto lock = m_blocks.try_lock_shared_rec();
		if (!lock->owns_lock()) {
			return m_blocks_update_last;
		}

#if !ENABLE_THREADS
		auto lock_map = m_nothread_locker.try_lock_unique_rec();
		if (!lock_map->owns_lock())
			return m_blocks_update_last;
#endif

		auto m_blocks_size = m_blocks.size();
		std::unordered_set<MapBlock *> blocks_over_limit;
		if (max_loaded_blocks >= 0 &&
				m_blocks_size > static_cast<size_t>(max_loaded_blocks)) {
			using TimedBlock = std::pair<float, MapBlockPtr>;
			std::vector<TimedBlock> candidates;
			candidates.reserve(m_blocks_size);
			size_t invalid_blocks = 0;
			for (const auto &ir : m_blocks) {
				if (ir.second)
					candidates.emplace_back(ir.second->getUsageTimer(), ir.second);
				else
					++invalid_blocks;
			}

			const size_t excess = m_blocks_size - static_cast<size_t>(max_loaded_blocks);
			const size_t excess_live =
					excess > invalid_blocks ? excess - invalid_blocks : 0;
			const auto older_first = [](const TimedBlock &a, const TimedBlock &b) {
				return a.first > b.first;
			};
			if (excess_live < candidates.size())
				std::nth_element(candidates.begin(), candidates.begin() + excess_live,
						candidates.end(), older_first);
			blocks_over_limit.reserve(excess_live);
			for (size_t i = 0; i < excess_live; ++i)
				blocks_over_limit.emplace(candidates[i].second.get());
		}

		for (const auto &ir : m_blocks) {
			if (n++ < m_blocks_update_last) {
				continue;
			} else {
				m_blocks_update_last = 0;
			}
			++calls;

			const auto block = ir.second;
			if (!block) {
				blocks_delete.emplace_back(block);
				continue;
			}

			if (block->refGet()) {
				continue;
			}

			if (!block->isGenerated())
#if CHECK_CLIENT_BUILD()
				if (!block->getLodMesh(0, true))
#endif
				{
					blocks_delete.emplace_back(block);
					continue;
				}

			{
				const auto lock = block->try_lock_unique_rec();
				if (!lock->owns_lock()) {
					continue;
				}
				if (block->getUsageTimer() > unload_timeout ||
						blocks_over_limit.contains(
								block.get())) { // block->refGet() <= 0 &&
					const v3bpos_t p = block->getPos();
					if (block->getModified() != MOD_STATE_CLEAN)
						changed_blocks_for_merge.emplace(p);

					// infostream<<" deleting block p="<<p<<"
					// ustimer="<<block->getUsageTimer() <<" to="<< unload_timeout<<"
					// inc="<<(uptime - block->m_uptime_timer_last)<<"
					// state="<<block->getModified()<<std::endl;
					//  Save if modified
					if (block->getModified() != MOD_STATE_CLEAN &&
							save_before_unloading) {
						// modprofiler.add(block->getModifiedReasonString(), 1);
						if (!save_started++)
							beginSave();
						if (!saveBlock(block.get())) {
							continue;
						}
						saved_blocks_count++;
					}

					blocks_delete.emplace_back(block);

					if (unloaded_blocks)
						unloaded_blocks->push_back(p);

					deleted_blocks_count++;
				} else {
					if (!block->m_uptime_timer_last) // not very good place, but minimum
													 // modifications
						block->m_uptime_timer_last = uptime - 0.1;
					block->incrementUsageTimer(uptime - block->m_uptime_timer_last);
					block->m_uptime_timer_last = uptime;

					block_count_all++;
				}

			} // block lock

			if (calls > std::max(size_t(100), m_blocks_size / 10) &&
					porting::getTimeMs() > end_ms) {
				m_blocks_update_last = n;
				break;
			}
		}
	}
	if (save_started)
		endSave();

	if (!calls)
		m_blocks_update_last = 0;

	for (auto &block : blocks_delete) {
		if (!block)
			continue;
		const auto lock = m_blocks.lock_unique_rec();
		const auto it = m_blocks.find(block->getPos());
		if (it != m_blocks.end() && it->second == block && !block->refGet())
			eraseBlock(block);
	}

	// Finally delete the empty sectors

	if (deleted_blocks_count != 0) {
		if (m_blocks_update_last)
			infostream << "ServerMap: timerUpdate(): Blocks processed:" << calls << "/"
					   << m_blocks.size() << " to " << m_blocks_update_last << std::endl;
		PrintInfo(infostream); // ServerMap/ClientMap:
		infostream << "Unloaded " << deleted_blocks_count << "/"
				   << (block_count_all + deleted_blocks_count) << " blocks from memory";
		infostream << " (deleteq1=" << m_blocks_delete_1.size()
				   << " deleteq2=" << m_blocks_delete_2.size() << ")";
		if (saved_blocks_count)
			infostream << ", of which " << saved_blocks_count << " were written";
		/*
				infostream<<", "<<block_count_all<<" blocks in memory";
		*/
		infostream << "." << std::endl;
		if (saved_blocks_count != 0) {
			PrintInfo(infostream); // ServerMap/ClientMap:
			// infostream<<"Blocks modified by: "<<std::endl;
			modprofiler.print(infostream);
		}
	}
	return m_blocks_update_last;
}

/**
 * Get the ground level by searching for a non CONTENT_AIR node in a column from top to
 * bottom
 */
pos_t ServerMap::findGroundLevel(v2pos_t p2d, bool cacheBlocks)
{

	pos_t level;

	// The reference height is the original mapgen height
	pos_t referenceHeight = m_emerge->getGroundLevelAtPoint(p2d);
	pos_t maxSearchHeight = 63 + referenceHeight;
	pos_t minSearchHeight = -63 + referenceHeight;
	v3pos_t probePosition(p2d.X, maxSearchHeight, p2d.Y);
	v3pos_t blockPosition = getNodeBlockPos(probePosition);
	v3pos_t prevBlockPosition = blockPosition;

	MAP_NOTHREAD_LOCK(this);

	// Cache the block to be inspected.
	if (cacheBlocks) {
		emergeBlock(blockPosition, false);
	}

	// Probes the nodes in the given column
	for (; probePosition.Y > minSearchHeight; probePosition.Y--) {
		if (cacheBlocks) {
			// Calculate the block position of the given node
			blockPosition = getNodeBlockPos(probePosition);

			// If the node is in an different block, cache it
			if (blockPosition != prevBlockPosition) {
				emergeBlock(blockPosition, false);
				prevBlockPosition = blockPosition;
			}
		}

		MapNode node = getNode(probePosition);
		if (node.getContent() != CONTENT_IGNORE && node.getContent() != CONTENT_AIR) {
			break;
		}
	}

	// Could not determine the ground. Use map generator noise functions.
	if (probePosition.Y == minSearchHeight) {
		level = referenceHeight;
	} else {
		level = probePosition.Y;
	}

	return level;
}

void ServerMap::prepareBlock(MapBlock *block)
{
	ServerEnvironment *senv = &((Server *)m_gamedef)->getEnv();

	// Calculate weather conditions
	//block->heat_last_update     = 0;
	//block->humidity_last_update = 0;
	const v3pos_t p = block->getPos() * MAP_BLOCKSIZE;
	updateBlockHeat(senv, p, block);
	updateBlockHumidity(senv, p, block);
	updateBlockWind(senv, p, block);
}

#if 0
MapBlockPtr ServerMap::loadBlockPtr(v3bpos_t p3d)
{
	if (!m_map_loading_enabled) {
		return {};
	}

	ScopeProfiler sp(g_profiler, "ServerMap::loadBlock");
	const auto sector = this;
	MapBlockPtr block;
	try {
		std::string blob;
		m_db.dbase->loadBlock(p3d, &blob);
		if (!blob.length() && m_db.dbase_ro) {
			m_db.dbase_ro->loadBlock(p3d, &blob);
		}
		if (!blob.length()) {
			m_db_miss.emplace(p3d);
			return nullptr;
		}

		std::istringstream is(blob, std::ios_base::binary);

		u8 version = SER_FMT_VER_INVALID;
		is.read((char *)&version, 1);

		if (is.fail()) {
			throw SerializationError("ServerMap::loadBlock(): Failed"
									 " to read MapBlock version");
		}
		/*u32 block_size = MapBlock::serializedLength(version);
		SharedBuffer<u8> data(block_size);
		is.read((char*)*data, block_size);*/

		// This will always return a sector because we're the server
		//MapSector *sector = emergeSector(p2d);

		bool created_new = false;
		block = sector->getBlock(p3d, false, true);
		if (block == NULL) {
			block = sector->createBlankBlockNoInsert(p3d);
			created_new = true;
		}

		// Read basic data
		if (!block->deSerialize(is, version, true)) {
			if (created_new && block)
				//delete block;
				return nullptr;
		}

		// If it's a new block, insert it to the map
		if (created_new)
			if (!sector->insertBlock(block)) {
				//delete block;
				return nullptr;
			}

		if (!g_settings->getBool("liquid_real")) {
			ReflowScan scanner(this, m_emerge->ndef);
			scanner.scan(block.get(), &m_transforming_liquid);
		}

		// We just loaded it from, so it's up-to-date.
		block->resetModified();

		/*
		if (block->getLightingExpired()) {
			verbosestream<<"Loaded block with exiried lighting. (maybe sloooow appear), try recalc " << p3d<<std::endl;
			lighting_modified_blocks.set(p3d, nullptr);
		}
*/

		//MapBlock *block = getBlockNoCreateNoEx(blockpos);
		if (created_new && (block != NULL)) {
			std::map<v3bpos_t, MapBlock *> modified_blocks;
			// Fix lighting if necessary
			voxalgo::update_block_border_lighting(this, block.get(), modified_blocks);
			if (!modified_blocks.empty()) {
				//Modified lighting, send event
				MapEditEvent event;
				event.type = MEET_OTHER;
				for (auto it = modified_blocks.begin(); it != modified_blocks.end(); ++it)
					event.modified_blocks.push_back(it->first);
				dispatchEvent(event);
			}
		}

		return block;
	} catch (const std::exception &e) {
		//if (block)
		//	delete block;

		errorstream << "Invalid block data in database" << " (" << p3d.X << "," << p3d.Y
					<< "," << p3d.Z << ")" << " (SerializationError): " << e.what()
					<< std::endl;

		// TODO: Block should be marked as invalid in memory so that it is
		// not touched but the game can run

		if (g_settings->getBool("ignore_world_load_errors")) {
			errorstream << "Ignoring block load error. Duck and cover! "
						<< "(ignore_world_load_errors)" << std::endl;
		} else {
			throw SerializationError("Invalid block data in database");
		}
	}
	return nullptr;
}
#endif

s32 ServerMap::save(ModifiedState save_level, float dedicated_server_step, bool breakable)
{
	if (!m_map_saving_enabled) {
		warningstream << "Not saving map, saving disabled." << std::endl;
		return 0;
	}

	const auto start_time = porting::getTimeUs();

	if (save_level == MOD_STATE_CLEAN)
		infostream << "ServerMap: Saving whole map, this can take time." << std::endl;

	if (m_map_metadata_changed || save_level == MOD_STATE_CLEAN) {
		if (settings_mgr.saveMapMeta())
			m_map_metadata_changed = false;
	}

	// Profile modified reasons
	Profiler modprofiler;

	u32 block_count = 0;
	u32 block_count_all = 0; // Number of blocks in memory

	// Don't do anything with sqlite unless something is really saved
	bool save_started = false;
	u32 n = 0, calls = 0;
	const auto end_ms = porting::getTimeMs() + u32(1000 * dedicated_server_step);
	if (!breakable)
		m_blocks_save_last = 0;

	MAP_NOTHREAD_LOCK(this);

	{
		auto lock =
				breakable ? m_blocks.try_lock_shared_rec() : m_blocks.lock_shared_rec();
		if (!lock->owns_lock())
			return m_blocks_save_last;

		for (const auto &[pos, block] : m_blocks) {
			if (n++ < m_blocks_save_last)
				continue;
			else
				m_blocks_save_last = 0;
			++calls;

			if (!block)
				continue;

			block_count_all++;

			if (block->getModified() >= (u32)save_level) {
				// Lazy beginSave()
				if (!save_started) {
					beginSave();
					save_started = true;
				}

				//modprofiler.add(block->getModifiedReasonString(), 1);

				const auto lock = breakable ? block->try_lock_unique_rec()
											: block->lock_unique_rec();
				if (!lock->owns_lock())
					continue;

				saveBlock(block.get());
				block_count++;
			}
			if (breakable && porting::getTimeMs() > end_ms) {
				m_blocks_save_last = n;
				break;
			}
		}
	}
	if (!calls)
		m_blocks_save_last = 0;

	if (save_started)
		endSave();

	/*
		Only print if something happened or saved whole map
	*/
	if (/*save_level == MOD_STATE_CLEAN
			||*/
			block_count != 0) {
		infostream << "ServerMap: Written: " << block_count << " blocks" << ", "
				   << block_count_all << " blocks in memory."

				   << " Total=" << m_blocks.size() << ".";
		if (m_blocks_save_last)
			infostream << " Break at " << m_blocks_save_last;
		infostream

				<< std::endl;
		PrintInfo(infostream); // ServerMap/ClientMap:
		//infostream<<"Blocks modified by: "<<std::endl;
		modprofiler.print(infostream);
	}

	const auto end_time = porting::getTimeUs();

	m_save_time_counter->increment(end_time - start_time);

	reportMetrics(end_time - start_time, block_count, block_count_all);

	return m_blocks_save_last;
}

int Server::save(float dtime, float dedicated_server_step, bool breakable)
{
	// Save map, players and auth stuff
	int ret = 0;
	float &counter = m_savemap_timer;
	counter += dtime;
	static thread_local const float save_interval =
			g_settings->getFloat("server_map_save_interval");
	if (counter >= save_interval) {
		counter = 0.0;
		TimeTaker timer_step("Server step: Save map, players and auth stuff");
		//MutexAutoLock lock(m_env_mutex);

		ScopeProfiler sp(g_profiler, "Server: map saving (sum)");

		// Save changed parts of map
		if (m_env->getMap().save(
					MOD_STATE_WRITE_NEEDED, dedicated_server_step, breakable)) {
			// partial save, will continue on next step
			counter = g_settings->getFloat("server_map_save_interval");
			++ret;
			if (breakable)
				goto save_break;
		}

		// Save ban file
		if (m_banmanager->isModified()) {
			m_banmanager->save();
		}

		// Save players
		m_env->saveLoadedPlayers();

		// Save environment metadata
		m_env->saveMeta();

		stat.save();
		m_env->blocks_with_abm.save();
	}
save_break:;

	return ret;
}
// Copypaste of isBlockOccluded working without block data

inline core::aabbox3d<bpos_t> getBox(const v3bpos_t &pos)
{
	return core::aabbox3d<bpos_t>(
			pos, pos + v3bpos_t(MAP_BLOCKSIZE, MAP_BLOCKSIZE, MAP_BLOCKSIZE) -
						 v3bpos_t(1, 1, 1));
}

#if 0
bool Map::isBlockOccluded(const v3pos_t &pos, const v3pos_t &cam_pos_nodes)
{
	// Check occlusion for center and all 8 corners of the mapblock
	// Overshoot a little for less flickering
	static const pos_t bs2 = MAP_BLOCKSIZE / 2 + 1;
	static const v3pos_t dir9[9] = {
			v3pos_t(0, 0, 0),
			v3pos_t(1, 1, 1) * bs2,
			v3pos_t(1, 1, -1) * bs2,
			v3pos_t(1, -1, 1) * bs2,
			v3pos_t(1, -1, -1) * bs2,
			v3pos_t(-1, 1, 1) * bs2,
			v3pos_t(-1, 1, -1) * bs2,
			v3pos_t(-1, -1, 1) * bs2,
			v3pos_t(-1, -1, -1) * bs2,
	};

	auto pos_blockcenter = pos + (MAP_BLOCKSIZE / 2);

	// Starting step size, value between 1m and sqrt(3)m
	float step = BS * 1.2f;
	// Multiply step by each iteraction by 'stepfac' to reduce checks in distance
	float stepfac = 1.05f;

	float start_offset = BS * 1.0f;

	// The occlusion search of 'isOccluded()' must stop short of the target
	// point by distance 'end_offset' to not enter the target mapblock.
	// For the 8 mapblock corners 'end_offset' must therefore be the maximum
	// diagonal of a mapblock, because we must consider all view angles.
	// sqrt(1^2 + 1^2 + 1^2) = 1.732
	float end_offset = -BS * MAP_BLOCKSIZE * 1.732f;

	// to reduce the likelihood of falsely occluded blocks
	// require at least two solid blocks
	// this is a HACK, we should think of a more precise algorithm
	u32 needed_count = 2;

	// Additional occlusion check, see comments in that function
	v3pos_t check;
	if (determineAdditionalOcclusionCheck(cam_pos_nodes, getBox(pos), check)) {
		// node is always on a side facing the camera, end_offset can be lower
		if (!isOccluded(cam_pos_nodes, check, step, stepfac, start_offset, -1.0f,
					needed_count))
			return false;
	}

	for (const auto &dir : dir9) {
		if (!isOccluded(cam_pos_nodes, pos_blockcenter + dir, step, stepfac, start_offset,
					end_offset, needed_count))
			return false;
	}
	return true;
}
#endif
