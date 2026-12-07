#pragma once

#include <string>
#include <json/value.h>

#include "client/inputhandler.h"

bool getMCPGameKey(const std::string &name, GameKeyType &key);
bool validateMCPToolArguments(
		const std::string &tool, const Json::Value &args, std::string &error);
