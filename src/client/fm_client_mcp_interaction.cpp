/*
Copyright (C) 2026 proller <proler@gmail.com>
*/

/*
This file is part of Freeminer.

Freeminer is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Freeminer is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "client/fm_client_mcp_interaction.h"
#include "client/inputhandler.h"
#include "client/localplayer.h"
#include "clientmap.h"
#include "constants.h"
#include "inventory.h"
#include "itemdef.h"
#include "nodedef.h"
#include "util/numeric.h"

#include <cmath>

#include "config.h"
#if USE_CLIENT_MCP

bool selectMCPWieldedItem(
		Client *client, LocalPlayer *player, const Json::Value &args, Json::Value &status)
{
	if (!player) {
		status["success"] = false;
		status["error"] = "No local player";
		return false;
	}

	const InventoryList *mainlist = player->inventory.getList("main");
	const u16 hotbar_size = player->getMaxHotbarItemcount();
	status["hotbar_size"] = static_cast<int>(hotbar_size);

	if (!mainlist || hotbar_size == 0) {
		status["success"] = false;
		status["error"] = "Player hotbar is not available";
		return false;
	}

	if (args.isMember("slot")) {
		int slot = args["slot"].asInt();
		if (slot < 0 || slot >= (int)hotbar_size) {
			status["success"] = false;
			status["error"] = "Hotbar slot is out of range";
			return false;
		}

		client->setPlayerItem((u16)slot);
		client->pressMCPKey(static_cast<int>(GameKeyType::SLOT_1) + slot);
		status["success"] = true;
		status["slot"] = static_cast<int>(slot);
		status["item"] = mainlist->getItem(slot).getItemString();
		return true;
	}

	if (!args.isMember("item")) {
		u16 slot = player->getWieldIndex();
		if (slot >= mainlist->getSize()) {
			status["success"] = false;
			status["error"] = "Current wield slot is out of range";
			return false;
		}
		status["success"] = true;
		status["slot"] = slot;
		status["item"] = mainlist->getItem(slot).getItemString();
		return true;
	}

	std::string item_name = args["item"].asString();
	for (u16 i = 0; i < hotbar_size; i++) {
		const ItemStack &stack = mainlist->getItem(i);
		if (!stack.empty() && stack.name == item_name) {
			client->setPlayerItem(i);
			client->pressMCPKey(static_cast<int>(GameKeyType::SLOT_1) + i);
			status["success"] = true;
			status["slot"] = static_cast<int>(i);
			status["item"] = stack.getItemString();
			return true;
		}
	}

	status["success"] = false;
	status["error"] = "Item is not present in the hotbar";
	status["item"] = item_name;
	return false;
}

bool makeMCPPlacePointedThing(Client *client, v3pos_t target, const Json::Value &args,
		PointedThing &pointed, Json::Value &status)
{
	static const v3pos_t dirs[] = {
			v3pos_t(0, -1, 0),
			v3pos_t(0, 1, 0),
			v3pos_t(-1, 0, 0),
			v3pos_t(1, 0, 0),
			v3pos_t(0, 0, -1),
			v3pos_t(0, 0, 1),
	};

	ClientMap &map = client->getEnv().getClientMap();
	const NodeDefManager *ndef = client->getNodeDefManager();
	auto try_under = [&](const auto &under) -> bool {
		auto normal_i = target - under;
		if (std::abs(normal_i.X) + std::abs(normal_i.Y) + std::abs(normal_i.Z) != 1)
			return false;

		bool under_ok = false;
		MapNode under_node = map.getNode(under, &under_ok);
		if (!under_ok)
			return false;

		const ContentFeatures &under_features = ndef->get(under_node);
		if (under_features.buildable_to ||
				under_features.pointable == PointabilityType::POINTABLE_NOT)
			return false;

		v3f normal((f32)normal_i.X, (f32)normal_i.Y, (f32)normal_i.Z);
		auto point = intToFloat(under, BS) + v3fToOpos(normal * (BS * 0.5f));
		LocalPlayer *player = client->getEnv().getLocalPlayer();
		f32 distance_sq = player ? player->getPosition().getDistanceFromSQ(point) : 0.0f;
		pointed = PointedThing(under, target, under, point, normal, 0, distance_sq,
				under_features.pointable);

		status["under"]["x"] = under.X;
		status["under"]["y"] = under.Y;
		status["under"]["z"] = under.Z;
		status["under_name"] = under_features.name;
		return true;
	};

	if (args.isMember("under_x") && args.isMember("under_y") &&
			args.isMember("under_z")) {
		v3pos_t under(args["under_x"].asInt(), args["under_y"].asInt(),
				args["under_z"].asInt());
		if (try_under(under))
			return true;

		status["success"] = false;
		status["error"] = "Specified under node is not adjacent and pointable";
		return false;
	}

	for (const auto &dir : dirs) {
		if (try_under(target + dir))
			return true;
	}

	status["success"] = false;
	status["error"] = "No adjacent pointable support node found";
	return false;
}

PointedThing makeMCPNodePointedThing(
		Client *client, v3pos_t pos, const ContentFeatures &features)
{
	LocalPlayer *player = client->getEnv().getLocalPlayer();
	auto point = intToFloat(pos, BS);
	v3f normal(0.0f, 1.0f, 0.0f);
	f32 distance_sq = player ? player->getPosition().getDistanceFromSQ(point) : 0.0f;
	return PointedThing(pos, pos, pos, point, normal, 0, distance_sq, features.pointable);
}

void setMCPCameraTarget(Client *client, const v3opos_t &target)
{
	LocalPlayer *player = client->getEnv().getLocalPlayer();
	if (!player)
		return;

	const auto eye = player->getEyePosition();
	const auto delta = target - eye;
	const auto horizontal = std::sqrt(delta.X * delta.X + delta.Z * delta.Z);
	if (delta.getLengthSQ() < 0.0001f)
		return;

	constexpr f32 rad_to_deg = 180.0f / static_cast<f32>(M_PI);
	const f32 pitch = -std::atan2(delta.Y, horizontal) * rad_to_deg;
	const f32 yaw = -std::atan2(delta.X, delta.Z) * rad_to_deg;
	client->setMCPRotationTarget(pitch, yaw);
}

void setMCPCameraTarget(Client *client, v3pos_t pos)
{
	setMCPCameraTarget(client, intToFloat(pos, BS));
}

// MCP world actions should use normal movement and stay inside the server's
// interaction reach. The caller retries the action after the short movement
// pulse; that lets normal physics and collision determine whether the target
// can actually be reached.
bool approachMCPInteractionTarget(
		Client *client, const v3opos_t &target, Json::Value &status)
{
	LocalPlayer *player = client->getEnv().getLocalPlayer();
	if (!player) {
		status["success"] = false;
		status["error"] = "No local player";
		return false;
	}

	const auto position = player->getPosition();
	const auto delta = target - position;
	const auto distance = delta.getLength() / BS;
	constexpr f32 interaction_reach = 3.5f;
	if (distance <= interaction_reach)
		return true;

	setMCPCameraTarget(client, target);
	constexpr f32 rad_to_deg = 180.0f / static_cast<f32>(M_PI);
	PlayerControl control = player->control;
	control.yaw = -std::atan2(delta.X, delta.Z) * rad_to_deg;
	control.up = 1.0f;
	control.down = 0.0f;
	control.left = 0.0f;
	control.right = 0.0f;
	control.dig = false;
	control.place = false;
	control.setMovementFromKeys();
	client->setMCPPlayerControl(control, 750);
	status["success"] = true;
	status["state"] = "approaching";
	status["distance_nodes"] = distance;
	status["interaction_reach_nodes"] = interaction_reach;
	status["note"] =
			"Walking toward target with normal controls. Retry the interaction after movement.";
	return false;
}

bool approachMCPInteractionNode(Client *client, v3pos_t pos, Json::Value &status)
{
	return approachMCPInteractionTarget(client, intToFloat(pos, BS), status);
}

#endif
