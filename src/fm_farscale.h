// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2010-2014 celeron55, Perttu Ahola <celeron55@gmail.com>
// Copyright (C) 2010-2014 kwolekr, Ryan Kwolek <kwolekr@minetest.net>
#pragma once

#include "constants.h"
#include "irrlichttypes.h"

#include <algorithm>
#include <cmath>

template <typename type_scale, typename type_coord>
inline type_scale farscale(type_scale scale, type_coord z)
{
	return (1 + (1 - (FARSCALE_LIMIT * 1 - (fmod(fabs(z), FARSCALE_LIMIT))) /
								(FARSCALE_LIMIT * 1)) *
						(scale - 1));
}

template <typename type_scale, typename type_coord>
inline type_scale farscale(type_scale scale, type_coord x, type_coord z)
{
	return (1 + (1 - (FARSCALE_LIMIT * 2 - fmod(fabs(x) + fabs(z), FARSCALE_LIMIT * 2)) /
								(FARSCALE_LIMIT * 2)) *
						(scale - 1));
}

template <typename type_scale, typename type_coord>
inline type_scale farscale(type_scale scale, type_coord x, type_coord y, type_coord z)
{
	return (1 + (1 - (FARSCALE_LIMIT * 3 -
							 fmod(fabs(x) + fabs(y) + fabs(z), FARSCALE_LIMIT * 3)) /
								(FARSCALE_LIMIT * 3)) *
						(scale - 1));
}

// fm: parameters for distance-dependent noise scaling
struct FarScaleParams
{
	static constexpr double default_start = 0; //FARSCALE_LIMIT;

	opos_t value = 1;
	double period = 0;
	double reset = 0;
	double growth = 1;
	double maximum = 0;
	double start = default_start;

	FarScaleParams &operator=(opos_t v)
	{
		value = v;
		return *this;
	}
	operator opos_t() const { return value; }
	bool configured() const
	{
		return period != 0 || reset != 0 || growth != 1 || maximum > 0 ||
			   (start != default_start && variable());
	}
	bool variable() const
	{
		return value != 1 || growth != 1 || (maximum > 0 && maximum < 1);
	}
};

template <typename type_coord>
inline double farscale(const FarScaleParams &params, type_coord x, type_coord y)
{
	if (!params.configured())
		return farscale(params.value, x, y);
	double period = params.period > 0 ? params.period : FARSCALE_LIMIT * 2;
	double distance = std::fabs(double(x)) + std::fabs(double(y));
	distance = std::max(0.0, distance - std::max(0.0, params.start));
	double phase = std::fmod(distance, period);
	double cycle = std::floor(distance / period);
	double peak = params.value;
	if (cycle > 0 && peak != 0 && params.growth != 1)
		peak *= std::pow(std::max(0.0, params.growth), cycle);
	if (params.maximum > 0)
		peak = std::min(peak, params.maximum);
	double reset = std::max(0.0, std::min(double(params.reset), period));
	double value = phase / period;
	if (reset > 0) {
		if (phase < period - reset)
			value = phase / (period - reset);
		else {
			double t = (phase - (period - reset)) / reset;
			value = 1 - t * t * (3 - 2 * t);
		}
	}
	return value == 0 ? 1 : 1 + (peak - 1) * value;
}

template <typename type_coord>
inline double farscale(const FarScaleParams &params, type_coord z)
{
	if (!params.configured())
		return farscale(params.value, z);
	FarScaleParams adjusted = params;
	if (adjusted.period <= 0)
		adjusted.period = FARSCALE_LIMIT;
	return farscale(adjusted, double(z), 0.0);
}

template <typename type_coord>
inline double farscale(
		const FarScaleParams &params, type_coord x, type_coord y, type_coord z)
{
	if (!params.configured())
		return farscale(params.value, x, y, z);
	FarScaleParams adjusted = params;
	if (adjusted.period <= 0)
		adjusted.period = FARSCALE_LIMIT * 3;
	return farscale(
			adjusted, std::fabs(double(x)) + std::fabs(double(y)), std::fabs(double(z)));
}
// ===
