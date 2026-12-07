// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "noise.h"

inline void fmSetFarNoiseShape(
		NoiseParams &noise, float spread, float persist, float lacunarity, double start)
{
	noise.far_spread = spread == 1 ? FarScaleParams{}
								   : FarScaleParams{.value = spread,
											 .period = 110000,
											 .reset = 40000,
											 .start = start};
	noise.far_persist = persist == 1 ? FarScaleParams{}
									 : FarScaleParams{.value = persist,
											   .period = 67000,
											   .reset = 23000,
											   .start = start};
	noise.far_lacunarity = lacunarity == 1 ? FarScaleParams{}
										   : FarScaleParams{.value = lacunarity,
													 .period = 89000,
													 .reset = 32000,
													 .start = start};
}
