// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "settings.h"

// Older servers omit neutral profile fields when sending resolved mapgen settings.
inline void fmCompleteReceivedFarProfiles(Settings &settings)
{
	for (const auto &group_name : settings.getNames()) {
		SettingsPtr group;
		if (!settings.getGroupNoEx(group_name, group))
			continue;
		for (const char *name :
				{"far_scale", "far_spread", "far_persist", "far_lacunarity"}) {
			if (!group->existsLocal(name))
				continue;
			const std::string prefix = std::string(name) + "_";
			for (const char *field : {"start", "period", "reset", "growth", "maximum"}) {
				const auto key = prefix + field;
				if (!group->existsLocal(key))
					group->set(key, std::string_view(field) == "growth" ? "1" : "0");
			}
		}
	}
}
