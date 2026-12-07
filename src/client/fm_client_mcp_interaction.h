#pragma once

#include <json/value.h>

#include "client.h"
#include "util/pointedthing.h"

bool selectMCPWieldedItem(Client *client, LocalPlayer *player, const Json::Value &args,
		Json::Value &status);
bool makeMCPPlacePointedThing(Client *client, v3pos_t target, const Json::Value &args,
		PointedThing &pointed, Json::Value &status);
PointedThing makeMCPNodePointedThing(
		Client *client, v3pos_t pos, const ContentFeatures &features);
void setMCPCameraTarget(Client *client, const v3opos_t &target);
void setMCPCameraTarget(Client *client, v3pos_t pos);
bool approachMCPInteractionTarget(
		Client *client, const v3opos_t &target, Json::Value &status);
bool approachMCPInteractionNode(Client *client, v3pos_t pos, Json::Value &status);
