// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "irrlichttypes.h"

struct NoiseParams;

float fmNoiseFractal2D(const NoiseParams *np, float x, float y, s32 seed);
float fmNoiseFractal3D(const NoiseParams *np, float x, float y, float z, s32 seed);
