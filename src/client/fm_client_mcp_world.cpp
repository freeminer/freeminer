/*
Copyright (C) 2026 proller <proler@gmail.com>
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

#include "client.h"
#include "itemdef.h"
#include "client/inputhandler.h"

#include "config.h"
#if USE_CLIENT_MCP

#include <boost/asio/ip/address.hpp>
#include <boost/asio/post.hpp>
#include <websocketpp/http/constants.hpp>

#include "chat.h"
#include "chatmessage.h"
#include "client/localplayer.h"
#include "client/clientobject.h"
#include "client/content_cao.h"
#include "client/renderingengine.h"
#include "clientmap.h"
#include "constants.h"
#include "inventory.h"
#include "inventorymanager.h"
#include "irr_v3d.h"
#include "log.h"
#include "mapblock.h"
#include "mapnode.h"
#include "nodedef.h"
#include "settings.h"
#include "util/numeric.h"
#include "util/pointedthing.h"
#include "util/screenshot.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <unordered_map>

#if USE_CLIENT_MCP

Json::Value Client::getWorldContentAroundPlayer(int radius_blocks)
{
	Json::Value world_content;

	radius_blocks = rangelim(radius_blocks, 0, 3);

	LocalPlayer *player = m_env.getLocalPlayer();
	if (!player) {
		world_content["success"] = false;
		world_content["error"] = "No local player";
		return world_content;
	}
	world_content["success"] = true;

	auto player_pos = player->getPosition();
	auto player_block_pos = getNodeBlockPos(floatToInt(player_pos, BS));

	world_content["player_position"]["x"] = player_pos.X / BS;
	world_content["player_position"]["y"] = player_pos.Y / BS;
	world_content["player_position"]["z"] = player_pos.Z / BS;
	world_content["player_block_position"]["x"] = player_block_pos.X;
	world_content["player_block_position"]["y"] = player_block_pos.Y;
	world_content["player_block_position"]["z"] = player_block_pos.Z;
	world_content["radius_blocks"] = radius_blocks;

	ClientMap &map = m_env.getClientMap();
	Json::Value blocks_array(Json::arrayValue);

	const int max_blocks = 27;
	int block_count = 0;

	std::vector<v3pos_t> candidates;
	for (s32 x = -radius_blocks; x <= radius_blocks; ++x)
		for (s32 y = -radius_blocks; y <= radius_blocks; ++y)
			for (s32 z = -radius_blocks; z <= radius_blocks; ++z)
				candidates.emplace_back(player_block_pos.X + x, player_block_pos.Y + y,
						player_block_pos.Z + z);
	std::sort(candidates.begin(), candidates.end(),
			[&](const v3pos_t &a, const v3pos_t &b) {
				auto dist_sq = [&](const v3pos_t &p) {
					s64 x = (s64)p.X - player_block_pos.X;
					s64 y = (s64)p.Y - player_block_pos.Y;
					s64 z = (s64)p.Z - player_block_pos.Z;
					return x * x + y * y + z * z;
				};
				return dist_sq(a) < dist_sq(b);
			});

	for (const v3pos_t &block_pos : candidates) {
		if (block_count >= max_blocks)
			break;
		MapBlock *block = map.getBlockNoCreateNoEx(block_pos);

		if (!block)
			continue;

		Json::Value block_obj;
		block_obj["position"]["x"] = block_pos.X;
		block_obj["position"]["y"] = block_pos.Y;
		block_obj["position"]["z"] = block_pos.Z;
		block_obj["is_generated"] = block->isGenerated();
		block_obj["timestamp"] = static_cast<int>(block->getTimestamp());
		block_obj["is_air"] = block->isAir();

		Json::Value nodes_array(Json::arrayValue);
		int sample_count = 0;
		const int max_samples = 10;

		for (s16 nx = 0; nx < MAP_BLOCKSIZE && sample_count < max_samples; nx += 4) {
			for (s16 ny = 0; ny < MAP_BLOCKSIZE && sample_count < max_samples; ny += 4) {
				for (s16 nz = 0; nz < MAP_BLOCKSIZE && sample_count < max_samples;
						nz += 4) {
					v3pos_t node_pos(nx, ny, nz);
					MapNode node = block->getNodeNoCheck(node_pos);

					if (node.getContent() != CONTENT_AIR &&
							node.getContent() != CONTENT_IGNORE) {
						Json::Value node_obj;
						node_obj["pos"]["x"] = nx;
						node_obj["pos"]["y"] = ny;
						node_obj["pos"]["z"] = nz;
						node_obj["content"] = static_cast<int>(node.getContent());
						node_obj["name"] = getNodeDefManager()->get(node).name;
						node_obj["world_pos"]["x"] = block_pos.X * MAP_BLOCKSIZE + nx;
						node_obj["world_pos"]["y"] = block_pos.Y * MAP_BLOCKSIZE + ny;
						node_obj["world_pos"]["z"] = block_pos.Z * MAP_BLOCKSIZE + nz;
						nodes_array.append(node_obj);
						sample_count++;
					}
				}
			}
		}

		if (sample_count > 0)
			block_obj["sampled_nodes"] = nodes_array;
		block_obj["sample_count"] = sample_count;
		blocks_array.append(block_obj);
		block_count++;
	}

	world_content["blocks"] = blocks_array;
	world_content["block_count"] = (int)blocks_array.size();
	world_content["truncated"] = candidates.size() > static_cast<size_t>(max_blocks);
	world_content["sampling"] =
			"nearest loaded blocks; up to 10 sampled non-air nodes per block";

	return world_content;
}

#endif

#endif
