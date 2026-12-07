// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fm_far_noise_shape.h"
#include "mapgen_v7.h"

// Use these defaults only for plain v7. Other mapgens also use MapgenV7Params.
inline MapgenV7Params *fmCreateV7Params()
{
	auto *params = new MapgenV7Params;
	params->np_mount_height.far_scale = {.value = 1.65f,
			.period = 52000,
			.reset = 14000,
			.growth = 1.16,
			.maximum = 3.0,
			.start = 0};
	params->np_terrain_base.far_scale = {.value = 1.35f,
			.period = 37000,
			.reset = 11000,
			.growth = 1.08,
			.maximum = 2.0,
			.start = 0};
	params->np_terrain_alt.far_scale = {.value = 1.15f,
			.period = 27000,
			.reset = 8000,
			.growth = 1.06,
			.maximum = 1.4,
			.start = 0};
	params->np_height_select.far_scale = {.value = 1.2f,
			.period = 19000,
			.reset = 6000,
			.growth = 1.05,
			.maximum = 1.4,
			.start = 0};
	fmSetFarNoiseShape(params->np_mount_height, 1.05f, 0.94f, 0.99f, 0);
	params->np_floatland.far_scale = {
			.value = 1.35f, .period = 78000, .reset = 28000, .start = 0};
	params->np_cavern.far_scale = {
			.value = 1.20f, .period = 61000, .reset = 24000, .start = 0};
	params->np_cave1.far_scale = {
			.value = 1.10f, .period = 85000, .reset = 30000, .start = 31000};
	params->np_cave2.far_scale = {
			.value = 1.08f, .period = 117000, .reset = 40000, .start = 31000};
	params->np_dungeons.far_scale = {
			.value = 1.25f, .period = 137000, .reset = 48000, .start = 0};
	params->np_ridge_uwater.far_scale = {
			.value = 0.85f, .period = 76000, .reset = 30000, .start = 0};
	return params;
}
