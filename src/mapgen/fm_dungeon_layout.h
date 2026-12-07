// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fm_farscale.h"
#include "irr_v3d.h"

#include <limits>

inline double fmDungeonLayoutScale(const FarScaleParams &profile, const v3pos_t &p)
{
	const double scale = farscale(profile, p.X, p.Y, p.Z);
	return std::isfinite(scale) && scale > 0 ? scale : 1;
}

inline s32 fmDungeonRoomLimit(const FarScaleParams &profile, const v3pos_t &p)
{
	return static_cast<s32>(std::clamp(16 * fmDungeonLayoutScale(profile, p), 2.0,
			double(std::numeric_limits<u16>::max())));
}
