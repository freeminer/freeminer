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

#include "client/fm_client_mcp_validation.h"

#include "client/inputhandler.h"
#include "config.h"

#if USE_CLIENT_MCP
#include <cmath>
#include <limits>
#include <unordered_map>

bool getMCPGameKey(const std::string &name, GameKeyType &key)
{
	static const std::unordered_map<std::string, GameKeyType> key_map = {
			{"FORWARD", KeyType::FORWARD},
			{"BACKWARD", KeyType::BACKWARD},
			{"LEFT", KeyType::LEFT},
			{"RIGHT", KeyType::RIGHT},
			{"JUMP", KeyType::JUMP},
			{"AUX1", KeyType::AUX1},
			{"SNEAK", KeyType::SNEAK},
			{"AUTOFORWARD", KeyType::AUTOFORWARD},
			{"DIG", KeyType::DIG},
			{"PLACE", KeyType::PLACE},
			{"ESC", KeyType::ESC},
			{"CAMERA_YAW_LEFT", KeyType::CAMERA_YAW_LEFT},
			{"CAMERA_YAW_RIGHT", KeyType::CAMERA_YAW_RIGHT},
			{"CAMERA_PITCH_UP", KeyType::CAMERA_PITCH_UP},
			{"CAMERA_PITCH_DOWN", KeyType::CAMERA_PITCH_DOWN},
			{"DROP", KeyType::DROP},
			{"INVENTORY", KeyType::INVENTORY},
			{"CHAT", KeyType::CHAT},
			{"CMD", KeyType::CMD},
			{"CMD_LOCAL", KeyType::CMD_LOCAL},
			{"CONSOLE", KeyType::CONSOLE},
			{"MINIMAP", KeyType::MINIMAP},
			{"FREEMOVE", KeyType::FREEMOVE},
			{"PITCHMOVE", KeyType::PITCHMOVE},
			{"FASTMOVE", KeyType::FASTMOVE},
			{"NOCLIP", KeyType::NOCLIP},
			{"HOTBAR_PREV", KeyType::HOTBAR_PREV},
			{"HOTBAR_NEXT", KeyType::HOTBAR_NEXT},
			{"MUTE", KeyType::MUTE},
			{"INC_VOLUME", KeyType::INC_VOLUME},
			{"DEC_VOLUME", KeyType::DEC_VOLUME},
			{"CINEMATIC", KeyType::CINEMATIC},
			{"SCREENSHOT", KeyType::SCREENSHOT},
			{"TOGGLE_BLOCK_BOUNDS", KeyType::TOGGLE_BLOCK_BOUNDS},
			{"TOGGLE_HUD", KeyType::TOGGLE_HUD},
			{"TOGGLE_CHAT", KeyType::TOGGLE_CHAT},
			{"TOGGLE_FOG", KeyType::TOGGLE_FOG},
			{"TOGGLE_UPDATE_CAMERA", KeyType::TOGGLE_UPDATE_CAMERA},
			{"TOGGLE_DEBUG", KeyType::TOGGLE_DEBUG},
			{"TOGGLE_PROFILER", KeyType::TOGGLE_PROFILER},
			{"CAMERA_MODE", KeyType::CAMERA_MODE},
			{"INCREASE_VIEWING_RANGE", KeyType::INCREASE_VIEWING_RANGE},
			{"DECREASE_VIEWING_RANGE", KeyType::DECREASE_VIEWING_RANGE},
			{"RANGESELECT", KeyType::RANGESELECT},
			{"ZOOM", KeyType::ZOOM},
			{"QUICKTUNE_NEXT", KeyType::QUICKTUNE_NEXT},
			{"QUICKTUNE_PREV", KeyType::QUICKTUNE_PREV},
			{"QUICKTUNE_INC", KeyType::QUICKTUNE_INC},
			{"QUICKTUNE_DEC", KeyType::QUICKTUNE_DEC},
			{"PLAYERLIST", KeyType::PLAYERLIST},
	};
	if (const auto it = key_map.find(name); it != key_map.end()) {
		key = it->second;
		return true;
	}
	for (int slot = 1; slot <= 32; ++slot) {
		if (name == "SLOT_" + std::to_string(slot)) {
			key = static_cast<GameKeyType>(KeyType::SLOT_1 + slot - 1);
			return true;
		}
	}
	return false;
}

bool validateMCPToolArguments(
		const std::string &tool, const Json::Value &args, std::string &error)
{
	auto require = [&](const char *name, Json::ValueType type) {
		if (!args.isMember(name)) {
			error = std::string(name) + " is required";
			return false;
		}
		if (args[name].type() != type) {
			error = std::string(name) + " has the wrong type";
			return false;
		}
		return true;
	};
	auto require_integer = [&](const char *name) {
		if (!args.isMember(name)) {
			error = std::string(name) + " is required";
			return false;
		}
		if (!(args[name].isInt64() || args[name].isUInt64())) {
			error = std::string(name) + " must be an integer";
			return false;
		}
		const bool out_of_range =
				args[name].isUInt64()
						? args[name].asUInt64() > static_cast<Json::UInt64>(
														  std::numeric_limits<s32>::max())
						: args[name].asInt64() < std::numeric_limits<s32>::min() ||
								  args[name].asInt64() > std::numeric_limits<s32>::max();
		if (out_of_range) {
			error = std::string(name) + " is out of range";
			return false;
		}
		return true;
	};
	auto optional_type = [&](const char *name, Json::ValueType type) {
		if (args.isMember(name) && args[name].type() != type) {
			error = std::string(name) + " has the wrong type";
			return false;
		}
		return true;
	};
	auto optional_integer = [&](const char *name) {
		if (args.isMember(name) && !(args[name].isInt64() || args[name].isUInt64())) {
			error = std::string(name) + " must be an integer";
			return false;
		}
		const bool out_of_range =
				args.isMember(name) &&
				(args[name].isUInt64()
								? args[name].asUInt64() >
										  static_cast<Json::UInt64>(
												  std::numeric_limits<s32>::max())
								: args[name].asInt64() <
												  std::numeric_limits<s32>::min() ||
										  args[name].asInt64() >
												  std::numeric_limits<s32>::max());
		if (out_of_range) {
			error = std::string(name) + " is out of range";
			return false;
		}
		return true;
	};
	auto require_position = [&]() {
		return require_integer("x") && require_integer("y") && require_integer("z");
	};

	if (tool == "get_player_state" || tool == "get_pointed_thing" ||
			tool == "get_nearby_objects" || tool == "stop_player_control" ||
			tool == "take_screenshot")
		return true;
	if (tool == "get_inventory") {
		if (!optional_integer("node_x") || !optional_integer("node_y") ||
				!optional_integer("node_z"))
			return false;
		const int node_count = args.isMember("node_x") + args.isMember("node_y") +
							   args.isMember("node_z");
		if (node_count != 0 && node_count != 3) {
			error = "node_x, node_y and node_z must be provided together";
			return false;
		}
		for (const char *axis : {"x", "y", "z"}) {
			const std::string key = std::string("node_") + axis;
			if (args.isMember(key) &&
					(args[key].asInt64() < std::numeric_limits<s16>::min() ||
							args[key].asInt64() > std::numeric_limits<s16>::max())) {
				error = key + " is out of map coordinate range";
				return false;
			}
		}
		return true;
	}
	if (tool == "send_chat_message")
		return require("message", Json::stringValue);
	if (tool == "get_chat_messages")
		return optional_integer("count") &&
			   (!args.isMember("count") || args["count"].asInt64() >= 1) &&
			   optional_integer("after_id") &&
			   (!args.isMember("after_id") || args["after_id"].asInt64() >= 0) &&
			   optional_type("buffer", Json::stringValue);
	if (tool == "get_node" || tool == "dig_node" || tool == "move_player_to" ||
			tool == "teleport_player")
		return require_position();
	if (tool == "get_nodes_area")
		return require_integer("min_x") && require_integer("min_y") &&
			   require_integer("min_z") && require_integer("max_x") &&
			   require_integer("max_y") && require_integer("max_z");
	if (tool == "set_wielded_item")
		return optional_integer("slot") && optional_type("item", Json::stringValue);
	if (tool == "move_inventory_item") {
		if (!require_integer("from_index") || !require_integer("to_index") ||
				!optional_integer("count") ||
				!optional_type("from_list", Json::stringValue) ||
				!optional_type("to_list", Json::stringValue) ||
				!optional_integer("from_node_x") || !optional_integer("from_node_y") ||
				!optional_integer("from_node_z") || !optional_integer("to_node_x") ||
				!optional_integer("to_node_y") || !optional_integer("to_node_z"))
			return false;
		for (const char *prefix : {"from_node_", "to_node_"}) {
			const std::string p = prefix;
			const int node_count = args.isMember(p + "x") + args.isMember(p + "y") +
								   args.isMember(p + "z");
			if (node_count != 0 && node_count != 3) {
				error = p + "x, " + p + "y and " + p + "z must be provided together";
				return false;
			}
			for (const char *axis : {"x", "y", "z"}) {
				const std::string key = p + axis;
				if (args.isMember(key) &&
						(args[key].asInt64() < std::numeric_limits<s16>::min() ||
								args[key].asInt64() > std::numeric_limits<s16>::max())) {
					error = key + " is out of map coordinate range";
					return false;
				}
			}
		}
		if (args["from_index"].asInt64() < 0 || args["to_index"].asInt64() < 0 ||
				(args.isMember("count") && args["count"].asInt64() < 0)) {
			error = "inventory indices and count must be non-negative";
			return false;
		}
		return true;
	}
	if (tool == "craft" || tool == "get_world_content") {
		const char *field = tool == "craft" ? "count" : "radius";
		if (!optional_integer(field))
			return false;
		if (args.isMember(field) && args[field].asInt64() < 0) {
			error = std::string(field) + " must be non-negative";
			return false;
		}
		if (tool == "craft" && args.isMember(field) && args[field].asInt64() > 65535) {
			error = "count exceeds the supported craft count";
			return false;
		}
		return true;
	}
	if (tool == "use_item") {
		if (!optional_integer("slot") || !optional_integer("object_id") ||
				!optional_type("item", Json::stringValue) ||
				!optional_integer("node_x") || !optional_integer("node_y") ||
				!optional_integer("node_z"))
			return false;
		const int node_count = args.isMember("node_x") + args.isMember("node_y") +
							   args.isMember("node_z");
		if (node_count != 0 && node_count != 3) {
			error = "node_x, node_y and node_z must be provided together";
			return false;
		}
		for (const char *axis : {"x", "y", "z"}) {
			const std::string key = std::string("node_") + axis;
			if (args.isMember(key) &&
					(args[key].asInt64() < std::numeric_limits<s16>::min() ||
							args[key].asInt64() > std::numeric_limits<s16>::max())) {
				error = key + " is out of map coordinate range";
				return false;
			}
		}
		if (args.isMember("object_id") &&
				(args["object_id"].asInt64() <= 0 ||
						args["object_id"].asInt64() > std::numeric_limits<u16>::max())) {
			error = "object_id is out of range";
			return false;
		}
		return true;
	}
	if (tool == "interact_with_object" || tool == "punch_object") {
		if (!require_integer("object_id"))
			return false;
		if (args["object_id"].asInt64() <= 0 ||
				args["object_id"].asInt64() > std::numeric_limits<u16>::max()) {
			error = "object_id is out of range";
			return false;
		}
		return true;
	}
	if (tool == "place_node") {
		if (!require_position() || !optional_integer("slot") ||
				!optional_type("item", Json::stringValue) ||
				!optional_integer("under_x") || !optional_integer("under_y") ||
				!optional_integer("under_z"))
			return false;
		const int under_count = args.isMember("under_x") + args.isMember("under_y") +
								args.isMember("under_z");
		if (under_count != 0 && under_count != 3) {
			error = "under_x, under_y and under_z must be provided together";
			return false;
		}
		return true;
	}
	if (tool == "rotate_player") {
		if (!args.isMember("pitch") || !args["pitch"].isNumeric() ||
				!args.isMember("yaw") || !args["yaw"].isNumeric()) {
			error = "pitch and yaw must be numbers";
			return false;
		}
		if (!std::isfinite(args["pitch"].asDouble()) ||
				!std::isfinite(args["yaw"].asDouble())) {
			error = "pitch and yaw must be finite";
			return false;
		}
		return true;
	}
	if (tool == "look_at_position") {
		for (const char *axis : {"x", "y", "z"}) {
			const std::string key = axis;
			if (!args.isMember(key) || !args[key].isNumeric() ||
					!std::isfinite(args[key].asDouble())) {
				error = key + " must be a finite number";
				return false;
			}
		}
		return true;
	}
	if (tool == "look_at_object") {
		if (!require_integer("object_id"))
			return false;
		if (args["object_id"].asInt64() <= 0 ||
				args["object_id"].asInt64() > std::numeric_limits<u16>::max()) {
			error = "object_id is out of range";
			return false;
		}
		return true;
	}
	if (tool == "set_player_control") {
		for (const char *name : {"forward", "backward", "left", "right", "jump", "sneak",
					 "dig", "place", "aux1", "zoom"}) {
			if (!optional_type(name, Json::booleanValue))
				return false;
		}
		for (const char *name : {"pitch", "yaw"}) {
			if (args.isMember(name) &&
					(!args[name].isNumeric() || !std::isfinite(args[name].asDouble()))) {
				error = std::string(name) + " must be a finite number";
				return false;
			}
		}
		if (!optional_integer("duration_ms"))
			return false;
		if (args.isMember("duration_ms") && args["duration_ms"].asInt64() < 0) {
			error = "duration_ms must be non-negative";
			return false;
		}
		if (!args.isMember("forward") && !args.isMember("backward") &&
				!args.isMember("left") && !args.isMember("right") &&
				!args.isMember("jump") && !args.isMember("sneak") &&
				!args.isMember("dig") && !args.isMember("place") &&
				!args.isMember("aux1") && !args.isMember("zoom") &&
				!args.isMember("pitch") && !args.isMember("yaw")) {
			error = "at least one control field is required";
			return false;
		}
		return true;
	}
	if (tool == "press_keys") {
		if (!args.isMember("keys") || !args["keys"].isArray() || args["keys"].empty()) {
			error = "keys must be a non-empty array of game key names";
			return false;
		}
		if (!optional_integer("duration_ms") ||
				(args.isMember("duration_ms") &&
						(args["duration_ms"].asInt64() < 50 ||
								args["duration_ms"].asInt64() > 5000))) {
			error = "duration_ms must be between 50 and 5000";
			return false;
		}
		for (const auto &value : args["keys"]) {
			GameKeyType key;
			if (!value.isString() || !getMCPGameKey(value.asString(), key)) {
				error = "keys contains an unknown game key name";
				return false;
			}
		}
		return true;
	}

	// Unknown tools are handled by tools/call with an MCP invalid-params error.
	return true;
}

#endif
