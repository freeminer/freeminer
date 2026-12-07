// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Sample configurable profiles per position so results do not depend on map size.
#include "noise.h"

inline void fmNoiseMap(const NoiseParams &np, s32 seed, float *result,
		const float *persistence_map, u32 sx, u32 sy, u32 sz, bool is3d, double x,
		double y, double z, double world_x, double world_y, double world_z)
{

	double origin_distance = std::fabs(world_x) + std::fabs(world_y);
	if (is3d)
		origin_distance += std::fabs(world_z);
	const double origin_spread =
			(is3d ? farscale(np.far_spread, origin_distance, 0.0, 0.0)
				  : farscale(np.far_spread, origin_distance, 0.0));
	const double offset_x = (x - world_x) / origin_spread;
	const double offset_y = (y - world_y) / origin_spread;
	const double offset_z = (z - world_z) / origin_spread;
	for (u32 iz = 0; iz < sz; ++iz) {
		for (u32 iy = 0; iy < sy; ++iy) {
			for (u32 ix = 0; ix < sx; ++ix) {
				const size_t index = ix + size_t(sx) * (iy + size_t(sy) * iz);
				const double px = world_x + ix, py = world_y + iy, pz = world_z + iz;
				double distance = std::fabs(px) + std::fabs(py);
				if (is3d)
					distance += std::fabs(pz);
				const double spread = (is3d ? farscale(np.far_spread, distance, 0.0, 0.0)
											: farscale(np.far_spread, distance, 0.0));
				const double lacunarity =
						(is3d ? farscale(np.far_lacunarity, distance, 0.0, 0.0)
							  : farscale(np.far_lacunarity, distance, 0.0));
				const double persistence =
						(is3d ? farscale(np.far_persist, distance, 0.0, 0.0)
							  : farscale(np.far_persist, distance, 0.0));
				const double amplitude =
						(is3d ? farscale(np.far_scale, distance, 0.0, 0.0)
							  : farscale(np.far_scale, distance, 0.0));
				const double nx = (px + offset_x * spread) / (np.spread.X * spread);
				const double ny = (py + offset_y * spread) / (np.spread.Y * spread);
				const double nz = (pz + offset_z * spread) / (np.spread.Z * spread);
				float f = 1, g = 1, value = 0;
				for (u16 octave = 0; octave < np.octaves; ++octave) {
					float sample =
							is3d ? noise3d_value(nx * f, ny * f, nz * f,
										   seed + np.seed + octave,
										   np.flags & NOISE_FLAG_EASED)
								 : noise2d_value(nx * f, ny * f, seed + np.seed + octave,
										   np.flags & (NOISE_FLAG_DEFAULTS |
															  NOISE_FLAG_EASED));
					if (np.flags & NOISE_FLAG_ABSVALUE)
						sample = std::fabs(sample);
					value += g * sample;
					f *= np.lacunarity * lacunarity;
					g *= persistence_map ? persistence_map[index]
										 : np.persist * persistence;
				}
				result[index] = value * np.scale * amplitude + np.offset;
			}
		}
	}
}
