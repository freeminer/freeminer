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

weather::heat_t Map::getHeat(const v3pos_t &p, bool no_random)
{
	if (const auto block = getBlock(getNodeBlockPos(p), false, true)) {
		const auto value = block->heat + block->heat_add;
		return weather::heat_value(value + (no_random ? 0 : myrand_range(0, 1)));
	}
	// errorstream << "No heat for " << p.X<<"," << p.Z << std::endl;
	return 0;
}

weather::humidity_t Map::getHumidity(const v3pos_t &p, bool no_random)
{
	if (const auto block = getBlock(getNodeBlockPos(p), false, true)) {
		const auto value = block->humidity + block->humidity_add;
		return weather::humidity_value(value + (no_random ? 0 : myrand_range(0, 1)));
	}
	// errorstream << "No humidity for " << p.X<<"," << p.Z << std::endl;
	return 0;
}

weather::wind_t Map::getWind(const v3bpos_t &p, bool no_random)
{
	if (const auto block = getBlock(getNodeBlockPos(p), false, true)) {
		return block->wind.load();
	}
	return {};
}

weather::heat_t ServerMap::updateBlockHeat(ServerEnvironment *env, const v3pos_t &p,
		MapBlock *block, unordered_map_v3bpos<weather::heat_t> *cache, bool block_add)
{
	if (!env)
		return 0;
	const auto bp = getNodeBlockPos(p);
	// Retain ownership while sampling; callers supplying a block own its lifetime.
	const auto owner = block ? MapBlockPtr{} : getBlock(bp, false, true);
	if (!block)
		block = owner.get();
	const auto sample_base = [&]() -> std::optional<weather::heat_t> {
		if (cache) {
			if (const auto it = cache->find(bp); it != cache->end())
				return it->second;
		}
		auto *mapgen = m_emerge->getFirstMapgen();
		if (!mapgen)
			return std::nullopt;
		const auto value = mapgen->calcBlockHeat(bp * MAP_BLOCKSIZE, getSeed(),
				env->getTimeOfDayF(), env->getGameTime() * env->m_time_of_day_speed,
				env->m_use_weather);
		if (cache)
			(*cache)[bp] = value; // Caches always contain ambient values.
		return value;
	};
	const auto current_value = [&]() {
		return weather::heat_value(static_cast<float>(block->heat.load()) +
								   (block_add ? block->heat_add.load() : 0));
	};
	if (block) {
		std::lock_guard<std::mutex> lock(block->weather_state.mutex);
		if (block->heat_last_update)
			return current_value();
	}
	// Mapgen sampling may be expensive. Do it outside the weather mutex, then
	// recheck so an intervening simulation update always wins initialization.
	const auto sampled = sample_base();
	if (!block)
		return sampled.value_or(0);
	std::lock_guard<std::mutex> lock(block->weather_state.mutex);
	// Publication time is distinct from simulation time. Unavailable climate
	// data must not permanently initialize a block or poison the caller's cache.
	if (!block->heat_last_update && sampled) {
		block->heat = *sampled;
		block->heat_last_update = std::max<u32>(1, env->getGameTime());
	}
	return current_value();
}

weather::humidity_t ServerMap::updateBlockHumidity(ServerEnvironment *env,
		const v3pos_t &p, MapBlock *block,
		unordered_map_v3bpos<weather::humidity_t> *cache, bool block_add)
{
	if (!env)
		return 0;
	const auto bp = getNodeBlockPos(p);
	const auto owner = block ? MapBlockPtr{} : getBlock(bp, false, true);
	if (!block)
		block = owner.get();
	const auto sample_base = [&]() -> std::optional<weather::humidity_t> {
		if (cache) {
			if (const auto it = cache->find(bp); it != cache->end())
				return weather::humidity_value(it->second);
		}
		auto *mapgen = m_emerge->getFirstMapgen();
		if (!mapgen)
			return std::nullopt;
		const auto value = weather::humidity_value(mapgen->calcBlockHumidity(
				bp * MAP_BLOCKSIZE, getSeed(), env->getTimeOfDayF(),
				env->getGameTime() * env->m_time_of_day_speed, env->m_use_weather));
		if (cache)
			(*cache)[bp] = value;
		return value;
	};
	const auto current_value = [&]() {
		return weather::humidity_value(static_cast<float>(block->humidity.load()) +
									   (block_add ? block->humidity_add.load() : 0));
	};
	if (block) {
		std::lock_guard<std::mutex> lock(block->weather_state.mutex);
		if (block->humidity_last_update)
			return current_value();
	}
	// Mapgen sampling may be expensive. Do it outside the weather mutex, then
	// recheck so an intervening simulation update always wins initialization.
	const auto sampled = sample_base();
	if (!block)
		return sampled.value_or(0);
	std::lock_guard<std::mutex> lock(block->weather_state.mutex);
	// Publication time is distinct from simulation time. Unavailable climate
	// data must not permanently initialize a block or poison the caller's cache.
	if (!block->humidity_last_update && sampled) {
		block->humidity = *sampled;
		block->humidity_last_update = std::max<u32>(1, env->getGameTime());
	}
	return current_value();
}

u32 ServerMap::stepLoadedBlockWeather(
		ServerEnvironment *env, float dtime, unsigned int max_cycle_ms)
{
	if (!env || !env->m_use_weather || max_cycle_ms == 0)
		return 0;
	const u64 start_ms = porting::getTimeMs();
	const u64 end_ms = start_ms + max_cycle_ms;
	const auto now = env->getGameTime();
	const float gametime = now * env->m_time_of_day_speed;
	const float timeofday = env->getTimeOfDayF();
	auto *mapgen = m_emerge->getFirstMapgen();
	if (!mapgen)
		return 0;
	const auto seed = getSeed();
	u32 updated = 0;
	bool complete = false;
	while (porting::getTimeMs() < end_ms) {
		MapBlockPtr block;
		std::array<MapBlockPtr, 6> adjacent;
		v3bpos_t pos;
		{
			const auto map_lock = m_blocks.try_lock_shared_rec();
			if (!map_lock->owns_lock())
				break;
			// Local bucket iterators never outlive the map lock. Rehash restarts
			// traversal; per-block elapsed time prevents double integration.
			auto &blocks = static_cast<m_blocks_type::full_type &>(m_blocks);
			if (m_weather_bucket_count != blocks.bucket_count()) {
				m_weather_bucket_count = blocks.bucket_count();
				m_weather_update_last = m_weather_update_offset = 0;
			}
			while (m_weather_update_last < blocks.bucket_count() &&
					porting::getTimeMs() < end_ms) {
				auto it = blocks.begin(m_weather_update_last);
				const auto end = blocks.end(m_weather_update_last);
				size_t offset = 0;
				while (it != end && offset < m_weather_update_offset) {
					++it;
					++offset;
				}
				if (it == end) {
					++m_weather_update_last;
					m_weather_update_offset = 0;
					continue;
				}
				++m_weather_update_offset;
				pos = it->first;
				block = it->second;
				break;
			}
			if (m_weather_update_last >= blocks.bucket_count()) {
				m_weather_update_last = m_weather_update_offset = 0;
				complete = true;
				break;
			}
			if (!block)
				break;
			for (size_t i = 0; i < adjacent.size(); ++i) {
				const auto it = blocks.find(pos + g_6dirs[i]);
				if (it != blocks.end())
					adjacent[i] = it->second;
			}
		}
		if (!block->isGenerated())
			continue;
		const v3pos_t node_pos = pos * MAP_BLOCKSIZE;
		{
			std::unique_lock<std::mutex> lock(
					block->weather_state.mutex, std::try_to_lock);
			if (!lock.owns_lock() || (block->weather_state.initialized &&
											 block->weather_state.last_step == now))
				continue;
		}

		std::array<weather::Neighbor, 6> neighbors;
		for (size_t i = 0; i < neighbors.size(); ++i) {
			const auto &other = adjacent[i];
			if (!other || !other->isGenerated())
				continue;
			std::unique_lock<std::mutex> lock(
					other->weather_state.mutex, std::try_to_lock);
			if (!lock.owns_lock() || !other->heat_last_update ||
					!other->humidity_last_update)
				continue;
			const auto &sim = other->weather_state;
			const float heat =
					(sim.initialized ? sim.heat : other->heat.load()) + other->heat_add;
			const float humidity = weather::bounded(
					(sim.initialized ? sim.humidity : other->humidity.load()) +
							other->humidity_add,
					0.0f, 100.0f);
			neighbors[i] = weather::Neighbor({heat, humidity},
					weather::wind_t(g_6dirs[i].X, g_6dirs[i].Y, g_6dirs[i].Z));
		}
		const float base_heat =
				mapgen->calcBlockHeat(node_pos, seed, timeofday, gametime, true);
		const float base_humidity =
				mapgen->calcBlockHumidity(node_pos, seed, timeofday, gametime, true);
		weather::wind_t prevailing;
		const bool have_prevailing = mapgen->calcBlockWind(
				node_pos, seed, timeofday, gametime, true, &prevailing);
		std::unique_lock<std::mutex> lock(block->weather_state.mutex, std::try_to_lock);
		if (!lock.owns_lock())
			continue; // Leave its timestamp intact; the next visit catches up.
		auto &sim = block->weather_state;
		if (!sim.initialized) {
			sim.heat = block->heat_last_update ? block->heat.load() : base_heat;
			sim.humidity =
					block->humidity_last_update ? block->humidity.load() : base_humidity;
			sim.last_step =
					now - std::min<u32>(now, static_cast<u32>(std::max(0.0f, dtime)));
			sim.initialized = true;
		}
		// Catch up at most 20 seconds per visit, retaining the remaining debt.
		// One-second substeps keep transport stable even at maximum wind.
		const u32 elapsed = weather::step_seconds(now, sim.last_step);
		g_profiler->avg("ServerMap: weather lag seconds", now - sim.last_step);
		const float heat_add = block->heat_add;
		const float humidity_add = block->humidity_add;
		weather::Sample state{sim.heat + heat_add,
				weather::bounded(sim.humidity + humidity_add, 0.0f, 100.0f),
				block->wind.load()};
		for (u32 step = 0; step < elapsed; ++step) {
			if (porting::getTimeMs() >= end_ms)
				break;
			state = weather::integrate(state, neighbors, base_heat + heat_add,
					weather::bounded(base_humidity + humidity_add, 0.0f, 100.0f),
					have_prevailing ? &prevailing : nullptr, 1.0f);
			++sim.last_step;
		}
		sim.heat = state.heat - heat_add;
		sim.humidity = weather::bounded(state.humidity - humidity_add, 0.0f, 100.0f);
		block->heat = weather::heat_value(sim.heat);
		block->humidity = weather::humidity_value(sim.humidity);
		block->wind = state.wind;
		sim.wind_initialized = true;
		block->heat_last_update = std::max<u32>(1, sim.last_step);
		block->humidity_last_update = std::max<u32>(1, sim.last_step);
		++updated;
	}
	g_profiler->avg("ServerMap: weather active blocks", updated);
	g_profiler->avg("ServerMap: weather update ms", porting::getTimeMs() - start_ms);
	return complete ? 0 : 1;
}

weather::wind_t ServerMap::updateBlockWind(ServerEnvironment *env, const v3pos_t &p,
		MapBlock *block, unordered_map_v3bpos<weather::wind_t> *cache, bool block_add)
{
	const auto bp = getNodeBlockPos(p);
	const auto owner = block ? MapBlockPtr{} : getBlock(bp, false, true);
	if (!block)
		block = owner.get();
	if (!env || !env->m_use_weather) {
		if (block) {
			std::lock_guard<std::mutex> lock(block->weather_state.mutex);
			block->wind = weather::wind_t{};
			block->weather_state.wind_initialized = false;
		}
		if (cache)
			(*cache)[bp] = {};
		return {};
	}
	if (block && block_add) {
		std::lock_guard<std::mutex> lock(block->weather_state.mutex);
		if (block->weather_state.wind_initialized)
			return block->wind.load();
	}
	if (cache && block_add && cache->contains(bp))
		return cache->at(bp);

	struct sample_t
	{
		float heat = 0.0f;
		float humidity = 0.0f;
		float pressure = 0.0f;
	};

	const auto gametime = env->getGameTime();
	const auto timeofday = env->getTimeOfDayF();
	const auto totaltime = gametime * env->m_time_of_day_speed;
	auto *mapgen = m_emerge->getFirstMapgen();
	if (!mapgen)
		return {};

	const auto seed = getSeed();

	const auto sample = [&](const v3bpos_t &sample_bp) -> sample_t {
		const v3pos_t sample_p = sample_bp * MAP_BLOCKSIZE;
		// Getters initialize missing state once and never advance simulation.
		float heat = updateBlockHeat(
				env, sample_p, sample_bp == bp ? block : nullptr, nullptr, block_add);
		float humidity = updateBlockHumidity(
				env, sample_p, sample_bp == bp ? block : nullptr, nullptr, block_add);

		humidity = std::clamp(humidity, 0.0f, 100.0f);
		return {
				.heat = heat,
				.humidity = humidity,
				.pressure = weather::pressure(heat, humidity),
		};
	};

	const auto center = sample(bp);
	const auto x_neg = sample(bp + v3bpos_t(-1, 0, 0));
	const auto x_pos = sample(bp + v3bpos_t(1, 0, 0));
	const auto y_neg = sample(bp + v3bpos_t(0, -1, 0));
	const auto y_pos = sample(bp + v3bpos_t(0, 1, 0));
	const auto z_neg = sample(bp + v3bpos_t(0, 0, -1));
	const auto z_pos = sample(bp + v3bpos_t(0, 0, 1));

	const float avg_heat = (x_neg.heat + x_pos.heat + y_neg.heat + y_pos.heat +
								   z_neg.heat + z_pos.heat) /
						   6.0f;

	const float avg_humidity = (x_neg.humidity + x_pos.humidity + y_neg.humidity +
									   y_pos.humidity + z_neg.humidity + z_pos.humidity) /
							   6.0f;

	weather::wind_t wind;
	wind.X = (x_neg.pressure - x_pos.pressure) * 0.05f;
	wind.Z = (z_neg.pressure - z_pos.pressure) * 0.05f;
	wind.Y = std::clamp((center.heat - avg_heat) * 0.025f +
								(center.humidity - avg_humidity) * 0.01f +
								(y_neg.pressure - y_pos.pressure) * 0.005f,
			-1.5f, 2.5f);

	weather::wind_t mapgen_wind;
	if (mapgen->calcBlockWind(
				p, seed, timeofday, totaltime, env->m_use_weather, &mapgen_wind)) {
		mapgen_wind.Y = wind.Y;
		wind = mapgen_wind * 0.80f + wind * 0.20f;
	}

	wind = weather::limit_wind(wind);

	if (block && block_add) {
		std::lock_guard<std::mutex> lock(block->weather_state.mutex);
		if (block->weather_state.wind_initialized)
			wind = block->wind.load();
		else {
			block->wind = wind;
			block->weather_state.wind_initialized = true;
		}
	}

	if (cache && block_add)
		(*cache)[bp] = wind;

	return wind;
}
