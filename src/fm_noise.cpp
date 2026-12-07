// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2010-2014 celeron55, Perttu Ahola <celeron55@gmail.com>
// Copyright (C) 2010-2014 kwolekr, Ryan Kwolek <kwolekr@minetest.net>

#include "fm_noise.h"
#include "fm_noise_sampling.h"
#include "log_types.h"

#include <ostream>

std::ostream &operator<<(std::ostream &os, NoiseParams &np)
{
	os << "noiseprms[offset=" << np.offset << ",scale=" << np.scale
	   << ",spread=" << np.spread << ",seed=" << np.seed << ",octaves=" << np.octaves
	   << ",persist=" << np.persist << ",lacunarity=" << np.lacunarity
	   << ",flags=" << np.flags << ",far_scale=" << np.far_scale
	   << ",far_spread=" << np.far_spread << ",far_persist=" << np.far_persist
	   << ",far_lacunarity=" << np.far_lacunarity << "]";
	return os;
}

static float fmLegacyNoiseFractal2D(const NoiseParams *np, float x, float y, s32 seed)
{
	auto far_scale = farscale(np->far_scale.value, x, y);
	auto far_spread = farscale(np->far_spread.value, x, y);
	auto far_lacunarity = farscale(np->far_lacunarity.value, x, y);
	auto far_persist = farscale(np->far_persist.value, x, y);

	float a = 0;
	float f = 1.0;
	float g = 1.0;

	x /= np->spread.X * far_spread;
	y /= np->spread.Y * far_spread;
	seed += np->seed;

	for (size_t i = 0; i < np->octaves; i++) {
		float noiseval = noise2d_value(x * f, y * f, seed + i,
				np->flags & (NOISE_FLAG_DEFAULTS | NOISE_FLAG_EASED));

		if (np->flags & NOISE_FLAG_ABSVALUE)
			noiseval = std::fabs(noiseval);

		a += g * noiseval;
		f *= np->lacunarity * far_lacunarity;
		g *= np->persist * far_persist;
	}

	return np->offset + a * np->scale * far_scale;
}

float fmNoiseFractal2D(const NoiseParams *np, float x, float y, s32 seed)
{
	if (!np->farConfigured())
		return fmLegacyNoiseFractal2D(np, x, y, seed);

	auto far_scale = farscale(np->far_scale, x, y);
	auto far_spread = farscale(np->far_spread, x, y);
	auto far_lacunarity = farscale(np->far_lacunarity, x, y);
	auto far_persist = farscale(np->far_persist, x, y);

	float a = 0;
	float f = 1.0;
	float g = 1.0;

	x /= np->spread.X * far_spread;
	y /= np->spread.Y * far_spread;
	seed += np->seed;

	for (size_t i = 0; i < np->octaves; i++) {
		float noiseval = noise2d_value(x * f, y * f, seed + i,
				np->flags & (NOISE_FLAG_DEFAULTS | NOISE_FLAG_EASED));

		if (np->flags & NOISE_FLAG_ABSVALUE)
			noiseval = std::fabs(noiseval);

		a += g * noiseval;
		f *= np->lacunarity * far_lacunarity;
		g *= np->persist * far_persist;
	}

	return np->offset + a * np->scale * far_scale;
}

static float fmLegacyNoiseFractal3D(
		const NoiseParams *np, float x, float y, float z, s32 seed)
{
	auto far_scale = farscale(np->far_scale.value, x, y, z);
	auto far_spread = farscale(np->far_spread.value, x, y, z);
	auto far_lacunarity = farscale(np->far_lacunarity.value, x, y, z);
	auto far_persist = farscale(np->far_persist.value, x, y, z);

	float a = 0;
	float f = 1.0;
	float g = 1.0;

	x /= np->spread.X * far_spread;
	y /= np->spread.Y * far_spread;
	z /= np->spread.Z * far_spread;
	seed += np->seed;

	for (size_t i = 0; i < np->octaves; i++) {
		float noiseval = noise3d_value(
				x * f, y * f, z * f, seed + i, np->flags & NOISE_FLAG_EASED);

		if (np->flags & NOISE_FLAG_ABSVALUE)
			noiseval = std::fabs(noiseval);

		a += g * noiseval;
		f *= np->lacunarity * far_lacunarity;
		g *= np->persist * far_persist;
	}

	return np->offset + a * np->scale * far_scale;
}

float fmNoiseFractal3D(const NoiseParams *np, float x, float y, float z, s32 seed)
{
	if (!np->farConfigured())
		return fmLegacyNoiseFractal3D(np, x, y, z, seed);

	auto far_scale = farscale(np->far_scale, x, y, z);
	auto far_spread = farscale(np->far_spread, x, y, z);
	auto far_lacunarity = farscale(np->far_lacunarity, x, y, z);
	auto far_persist = farscale(np->far_persist, x, y, z);

	float a = 0;
	float f = 1.0;
	float g = 1.0;

	x /= np->spread.X * far_spread;
	y /= np->spread.Y * far_spread;
	z /= np->spread.Z * far_spread;
	seed += np->seed;

	for (size_t i = 0; i < np->octaves; i++) {
		float noiseval = noise3d_value(
				x * f, y * f, z * f, seed + i, np->flags & NOISE_FLAG_EASED);

		if (np->flags & NOISE_FLAG_ABSVALUE)
			noiseval = std::fabs(noiseval);

		a += g * noiseval;
		f *= np->lacunarity * far_lacunarity;
		g *= np->persist * far_persist;
	}

	return np->offset + a * np->scale * far_scale;
}

float *Noise::fmLegacyNoiseMap2D(float x, float y, float *persistence_map)
{
	auto far_scale = farscale(np.far_scale.value, x, y);
	auto far_spread = farscale(np.far_spread.value, x, y);
	auto far_lacunarity = farscale(np.far_lacunarity.value, x, y);
	auto far_persist = farscale(np.far_persist.value, x, y);

	float f = 1.0, g = 1.0;
	size_t bufsize = sx * sy;

	x /= np.spread.X * far_spread;
	y /= np.spread.Y * far_spread;

	memset(result, 0, sizeof(float) * bufsize);

	if (persistence_map) {
		if (!persist_buf)
			persist_buf = new float[bufsize];
		for (size_t i = 0; i != bufsize; i++)
			persist_buf[i] = 1.0;
	}

	for (size_t oct = 0; oct < np.octaves; oct++) {
		valueMap2D(x * f, y * f, f / np.spread.X * far_spread,
				f / np.spread.Y * far_spread, seed + np.seed + oct);

		updateResults(g, persist_buf, persistence_map, bufsize);

		f *= np.lacunarity * far_lacunarity;
		g *= np.persist * far_persist;
	}

	if (std::fabs(np.offset - 0.f) > 0.00001 || std::fabs(np.scale - 1.f) > 0.00001) {
		for (size_t i = 0; i != bufsize; i++)
			result[i] = result[i] * np.scale * far_scale + np.offset;
	}

	return result;
}

float *Noise::fmNoiseMap2D(
		double x, double y, float *persistence_map, double phase_x, double phase_y)
{
	if (!np.farConfigured())
		return fmLegacyNoiseMap2D(x, y, persistence_map);

	// fm: retain world coordinates for the configurable amplitude profile
	const double world_x = std::isnan(phase_x) ? x : phase_x;
	const double world_y = std::isnan(phase_y) ? y : phase_y;
	if (np.far_spread.variable() || np.far_persist.variable() ||
			np.far_lacunarity.variable()) {
		fmNoiseMap(np, seed, result, persistence_map, sx, sy, 1, false, x, y, 0, world_x,
				world_y, 0);
		return result;
	}
	// ===
	auto far_spread = farscale(np.far_spread, world_x, world_y);
	auto far_lacunarity = farscale(np.far_lacunarity, world_x, world_y);
	auto far_persist = farscale(np.far_persist, world_x, world_y);

	float f = 1.0, g = 1.0;
	size_t bufsize = sx * sy;

	x /= np.spread.X * far_spread;
	y /= np.spread.Y * far_spread;

	memset(result, 0, sizeof(float) * bufsize);

	if (persistence_map) {
		if (!persist_buf)
			persist_buf = new float[bufsize];
		for (size_t i = 0; i != bufsize; i++)
			persist_buf[i] = 1.0;
	}

	for (size_t oct = 0; oct < np.octaves; oct++) {
		valueMap2D(x * f, y * f, f / np.spread.X * (1.0 / far_spread),
				f / np.spread.Y * (1.0 / far_spread), seed + np.seed + oct);

		updateResults(g, persist_buf, persistence_map, bufsize);

		f *= np.lacunarity * far_lacunarity;
		g *= np.persist * far_persist;
	}

	// fm: apply the configured profile at each output position
	{
		for (size_t i = 0; i < bufsize; ++i) {
			double distance =
					std::fabs(world_x + i % sx) + std::fabs(world_y + (i / sx) % sy);
			double factor = farscale(np.far_scale, distance, 0.0);
			result[i] = result[i] * np.scale * factor + np.offset;
		}
	}

	return result;
}

float *Noise::fmLegacyNoiseMap3D(float x, float y, float z, float *persistence_map)
{
	auto far_scale = farscale(np.far_scale.value, x, y, z);
	auto far_spread = farscale(np.far_spread.value, x, y, z);
	auto far_lacunarity = farscale(np.far_lacunarity.value, x, y, z);
	auto far_persist = farscale(np.far_persist.value, x, y, z);

	float f = 1.0, g = 1.0;
	size_t bufsize = sx * sy * sz;

	x /= np.spread.X * far_spread;
	y /= np.spread.Y * far_spread;
	z /= np.spread.Z * far_spread;

	memset(result, 0, sizeof(float) * bufsize);

	if (persistence_map) {
		if (!persist_buf)
			persist_buf = new float[bufsize];
		for (size_t i = 0; i != bufsize; i++)
			persist_buf[i] = 1.0;
	}

	for (size_t oct = 0; oct < np.octaves; oct++) {
		valueMap3D(x * f, y * f, z * f, f / np.spread.X * far_spread,
				f / np.spread.Y * far_spread, f / np.spread.Z * far_spread,
				seed + np.seed + oct);

		updateResults(g, persist_buf, persistence_map, bufsize);

		f *= np.lacunarity * far_lacunarity;
		g *= np.persist * far_persist;
	}

	if (std::fabs(np.offset - 0.f) > 0.00001 || std::fabs(np.scale - 1.f) > 0.00001) {
		for (size_t i = 0; i != bufsize; i++)
			result[i] = result[i] * np.scale * far_scale + np.offset;
	}

	return result;
}

float *Noise::fmNoiseMap3D(double x, double y, double z, float *persistence_map,
		double phase_x, double phase_y, double phase_z)
{
	if (!np.farConfigured())
		return fmLegacyNoiseMap3D(x, y, z, persistence_map);

	// fm: retain world coordinates for the configurable amplitude profile
	const double world_x = std::isnan(phase_x) ? x : phase_x;
	const double world_y = std::isnan(phase_y) ? y : phase_y;
	const double world_z = std::isnan(phase_z) ? z : phase_z;
	if (np.far_spread.variable() || np.far_persist.variable() ||
			np.far_lacunarity.variable()) {
		fmNoiseMap(np, seed, result, persistence_map, sx, sy, sz, true, x, y, z, world_x,
				world_y, world_z);
		return result;
	}
	// ===
	auto far_spread = farscale(np.far_spread, world_x, world_y, world_z);
	auto far_lacunarity = farscale(np.far_lacunarity, world_x, world_y, world_z);
	auto far_persist = farscale(np.far_persist, world_x, world_y, world_z);

	float f = 1.0, g = 1.0;
	size_t bufsize = sx * sy * sz;

	x /= np.spread.X * far_spread;
	y /= np.spread.Y * far_spread;
	z /= np.spread.Z * far_spread;

	memset(result, 0, sizeof(float) * bufsize);

	if (persistence_map) {
		if (!persist_buf)
			persist_buf = new float[bufsize];
		for (size_t i = 0; i != bufsize; i++)
			persist_buf[i] = 1.0;
	}

	for (size_t oct = 0; oct < np.octaves; oct++) {
		valueMap3D(x * f, y * f, z * f, f / np.spread.X * (1.0 / far_spread),
				f / np.spread.Y * (1.0 / far_spread),
				f / np.spread.Z * (1.0 / far_spread), seed + np.seed + oct);

		updateResults(g, persist_buf, persistence_map, bufsize);

		f *= np.lacunarity * far_lacunarity;
		g *= np.persist * far_persist;
	}

	// fm: apply the configured profile at each output position
	{
		for (size_t i = 0; i < bufsize; ++i) {
			double distance =
					std::fabs(world_x + i % sx) + std::fabs(world_y + (i / sx) % sy);
			distance += std::fabs(world_z + i / (sx * sy));
			double factor = farscale(np.far_scale, distance, 0.0, 0.0);
			result[i] = result[i] * np.scale * factor + np.offset;
		}
	}

	return result;
}
