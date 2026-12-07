// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fm_far_noise_shape.h"
#include "mapgen_v5.h"
#include "mapgen_v6.h"
#include "mapgen_v7.h"
#include "mapgen_flat.h"
#include "mapgen_fractal.h"
#include "mapgen_valleys.h"
#include "mapgen_carpathian.h"

inline void fmFarTerrain(NoiseParams &noise, float value, double period, double maximum)
{
	noise.far_scale = {.value = value,
			.period = period,
			.reset = period * 0.3,
			.growth = 1.1,
			.maximum = maximum,
			.start = 31000};
}

inline MapgenV5Params *fmFarPresets(MapgenV5Params *p)
{
	fmFarTerrain(p->np_height, 1.4f, 47000, 2.2);
	fmFarTerrain(p->np_ground, 1.3f, 53000, 1.8);
	fmSetFarNoiseShape(p->np_ground, 1.04f, 1.10f, 1.01f, 31000);
	return p;
}
inline MapgenV6Params *fmFarPresets(MapgenV6Params *p)
{
	fmFarTerrain(p->np_terrain_base, 1.6f, 31000, 3.2);
	fmFarTerrain(p->np_terrain_higher, 2.8f, 47000, 8);
	fmSetFarNoiseShape(p->np_terrain_higher, 1.06f, 0.88f, 0.99f, 31000);
	p->np_beach.far_scale = {
			.value = 1.20f, .period = 73000, .reset = 28000, .start = 31000};
	fmFarTerrain(p->np_height_select, 1.45f, 17000, 2);
	return p;
}
inline MapgenV7Params *fmFarPresets(
		MapgenV7Params *p, float spread, float persist, float lacunarity)
{
	fmFarTerrain(p->np_mount_height, 1.65f, 52000, 3);
	fmFarTerrain(p->np_terrain_base, 1.35f, 37000, 2);
	fmSetFarNoiseShape(p->np_layers, spread, persist, lacunarity, 31000);
	return p;
}
inline MapgenFlatParams *fmFarPresets(MapgenFlatParams *p)
{
	fmFarTerrain(p->np_terrain, 1.5f, 41000, 2.5);
	fmSetFarNoiseShape(p->np_terrain, 1.05f, 0.90f, 1.0f, 31000);
	return p;
}
inline MapgenFractalParams *fmFarPresets(MapgenFractalParams *p)
{
	fmFarTerrain(p->np_seabed, 1.4f, 43000, 2);
	fmSetFarNoiseShape(p->np_seabed, 1.05f, 0.90f, 1.0f, 31000);
	return p;
}
inline MapgenValleysParams *fmFarPresets(MapgenValleysParams *p)
{
	fmFarTerrain(p->np_terrain_height, 1.45f, 47000, 2.4);
	fmSetFarNoiseShape(p->np_terrain_height, 1.06f, 0.92f, 0.99f, 31000);
	fmFarTerrain(p->np_valley_depth, 1.25f, 31000, 1.8);
	p->np_rivers.far_scale = {
			.value = 0.90f, .period = 81000, .reset = 32000, .start = 31000};
	return p;
}
inline MapgenCarpathianParams *fmFarPresets(MapgenCarpathianParams *p)
{
	fmFarTerrain(p->np_height1, 1.4f, 47000, 2);
	fmFarTerrain(p->np_ridge_terrain, 1.5f, 53000, 2.5);
	fmSetFarNoiseShape(p->np_ridge_mnt, 1.04f, 1.06f, 1.01f, 31000);
	return p;
}
