// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include "irrlichttypes.h"

namespace farmesh
{
enum class FarTreeKind
{
	none,
	deciduous,
	pine,
	jungle,
	acacia
};

// Only recognize surfaces that indicate vegetation. Unknown game materials are
// left alone instead of inventing trees in deserts, oceans or built-up areas.
inline FarTreeKind farTreeKind(const std::string &surface)
{
	if (surface.find("rainforest_litter") != std::string::npos)
		return FarTreeKind::jungle;
	if (surface.find("coniferous_litter") != std::string::npos ||
			surface.find("dirt_with_snow") != std::string::npos)
		return FarTreeKind::pine;
	if (surface.find("dry_grass") != std::string::npos)
		return FarTreeKind::acacia;
	if (surface.find("dirt_with_grass") != std::string::npos ||
			surface.find("grass_block") != std::string::npos)
		return FarTreeKind::deciduous;
	return FarTreeKind::none;
}

// Annual mean temperature avoids forests appearing in permanently frozen areas
// while keeping tree cover stable across daily and seasonal weather changes.
inline FarTreeKind farTreeClimate(FarTreeKind kind, double annual_heat)
{
	return annual_heat < -5.0 ? FarTreeKind::none : kind;
}

inline std::array<const char *, 2> farTreeLeafNames(FarTreeKind kind)
{
	switch (kind) {
	case FarTreeKind::deciduous:
		return {"default:leaves", "mcl_core:leaves"};
	case FarTreeKind::pine:
		return {"default:pine_needles", "mcl_core:spruceleaves"};
	case FarTreeKind::jungle:
		return {"default:jungleleaves", "mcl_core:jungleleaves"};
	case FarTreeKind::acacia:
		return {"default:acacia_leaves", "mcl_core:acacialeaves"};
	default:
		return {nullptr, nullptr};
	}
}

inline int64_t farTreeGrid(int64_t n)
{
	return n >= 0 ? n / 16 : -((-n + 15) / 16);
}

inline uint32_t farTreeHash(int64_t x, int64_t z, uint32_t seed)
{
	uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(z) * 0xd8163841u ^ seed;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	return h ^ (h >> 16);
}

inline bool farTreeCanopyStep(block_step_t step)
{
	return step > 0 && step < 4;
}

inline bool farForestCoverStep(block_step_t step)
{
	return step >= 4;
}

// Broad, world-aligned patches keep coarse forest cover stable across LODs.
// Grassland and savanna receive sparser coverage than forest litter and snow.
inline bool farForestCovered(FarTreeKind kind, int64_t x, int64_t z, uint32_t seed)
{
	if (kind == FarTreeKind::none)
		return false;
	const int64_t gx = farTreeGrid(farTreeGrid(x));
	const int64_t gz = farTreeGrid(farTreeGrid(z));
	const auto chance =
			kind == FarTreeKind::deciduous || kind == FarTreeKind::acacia ? 35u : 75u;
	return farTreeHash(gx, gz, seed) % 100 < chance;
}

// Match the terrain sampler's grid rounding, including below Y=0.
inline bool farForestSurfaceCell(int64_t y, int64_t ground_y, int64_t size, bool round_up)
{
	const auto offset = round_up ? y - ground_y : ground_y - y;
	return offset >= 0 && offset < size;
}

// X/Z cells extend forward from the sample; Y cells extend downwards.
inline bool farTreeIntersects(int64_t x, int64_t y, int64_t z, int64_t size,
		int64_t tree_x, int64_t ground_y, int64_t tree_z)
{
	constexpr int radius = 3;
	return x <= tree_x + radius && x + size - 1 >= tree_x - radius &&
		   z <= tree_z + radius && z + size - 1 >= tree_z - radius && y >= ground_y + 5 &&
		   y - size + 1 <= ground_y + 9;
}
} // namespace farmesh
