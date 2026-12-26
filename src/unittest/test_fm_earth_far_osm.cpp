// SPDX-License-Identifier: GPL-3.0-or-later
#include "test.h"
#include "mapgen/earth/fm_earth_far_osm_shape.h"
#include "mapgen/earth/fm_earth_far_osm_build.h"
#include "mapgen/earth/fm_earth_far_osm_cache.h"
#include "porting.h"
#include <filesystem>
#include <string>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

class TestFmEarthFarOsm : public TestBase
{
public:
	TestFmEarthFarOsm() { TestManager::registerTestModule(this); }
	const char *getName() override { return "TestFmEarthFarOsm"; }
	void runTests(IGameDef *) override
	{
		TEST(testParseMeters);
		TEST(testHeightMeters);
		TEST(testIsBuilding);
		TEST(testVisibleAtStep);
		TEST(testAssembleRings);
		TEST(testRasterizeRing);
		TEST(testFillTerrain);
		TEST(testVoxelizeBlock);
		TEST(testThinOutlineKeepsOneCell);
		TEST(testRoadRank);
		TEST(testRasterizeLine);
		TEST(testVoxelizeRoads);
		TEST(testLightThin);
		TEST(testCollectLights);
		TEST(testAirportAndWaterTags);
		TEST(testPaintStripsAndAreas);
		TEST(testStorableNodeName);
		TEST(testLandCover);
		TEST(testVoxelizeLand);
		TEST(testCacheInfo);
		TEST(testBuildCache);
		TEST(testLightPools);
		TEST(testSimplifyPolyline);
	}

	void testParseMeters();
	void testHeightMeters();
	void testIsBuilding();
	void testVisibleAtStep();
	void testAssembleRings();
	void testRasterizeRing();
	void testFillTerrain();
	void testVoxelizeBlock();
	void testThinOutlineKeepsOneCell();
	void testRoadRank();
	void testRasterizeLine();
	void testVoxelizeRoads();
	void testLightThin();
	void testCollectLights();
	void testAirportAndWaterTags();
	void testPaintStripsAndAreas();
	void testStorableNodeName();
	void testLandCover();
	void testVoxelizeLand();
	void testCacheInfo();
	void testBuildCache();
	void testLightPools();
	void testSimplifyPolyline();
};

static TestFmEarthFarOsm g_test_instance;

using namespace earth_far_osm;

namespace
{
using Ring = std::vector<Point>;
using Points = std::vector<Point>;
using Cells = std::array<Cell, block_volume>;

// A closed square outline, as OSM repeats the first node at its end.
Ring square(std::int32_t min, std::int32_t max, std::int64_t base = 0)
{
	return Ring{{base + 1, min, min}, {base + 2, max, min}, {base + 3, max, max},
			{base + 4, min, max}, {base + 1, min, min}};
}

Footprint footprint(const Ring &ring, Points &points, double height)
{
	Footprint result;
	result.min_x = result.max_x = ring.front().x;
	result.min_z = result.max_z = ring.front().z;
	for (const auto &point : ring) {
		result.min_x = std::min(result.min_x, point.x);
		result.max_x = std::max(result.max_x, point.x);
		result.min_z = std::min(result.min_z, point.z);
		result.max_z = std::max(result.max_z, point.z);
	}
	result.first = static_cast<std::uint32_t>(points.size());
	result.count = static_cast<std::uint32_t>(ring.size());
	result.area = ringArea(ring.data(), ring.size());
	result.height = height;
	points.insert(points.end(), ring.begin(), ring.end());
	return result;
}

std::size_t countCells(const Cells &cells, Cell cell)
{
	return static_cast<std::size_t>(std::count(cells.begin(), cells.end(), cell));
}

const auto flat_ground = [](std::int64_t, std::int64_t) { return 20.0; };

CacheInfo defaultCacheInfo()
{
	CacheInfo info;
	info.version = cache_version;
	info.max_step = cache_step_max;
	info.min_cells = 0.5;
	info.buildings = 12;
	info.roads = 12;
	info.lights = 11;
	info.airports = 13;
	info.water = 15;
	info.landcover = 15;
	return info;
}
} // namespace

void TestFmEarthFarOsm::testParseMeters()
{
	UASSERT(parseMeters("12").value_or(0.0) == 12.0);
	UASSERT(std::abs(parseMeters("12 m").value_or(0.0) - 12.0) < 1e-9);
	UASSERT(std::abs(parseMeters("12,5").value_or(0.0) - 12.5) < 1e-9);
	UASSERT(std::abs(parseMeters("~12").value_or(0.0) - 12.0) < 1e-9);
	UASSERT(std::abs(parseMeters("40 ft").value_or(0.0) - 40.0 * 0.3048) < 1e-9);
	UASSERT(std::abs(parseMeters("30'").value_or(0.0) - 30.0 * 0.3048) < 1e-9);
	UASSERT(!parseMeters("").has_value());
	UASSERT(!parseMeters("yes").has_value());
	UASSERT(!parseMeters("-5").has_value());
	UASSERT(!parseMeters("0").has_value());
	UASSERT(!parseMeters("50000").has_value());
}

void TestFmEarthFarOsm::testHeightMeters()
{
	HeightTags tags;
	tags.building = "yes";
	// Two levels and a roof without any height information.
	UASSERT(std::abs(heightMeters(tags) - 8.0) < 1e-9);

	HeightTags flat = tags;
	flat.roof_shape = "flat";
	UASSERT(std::abs(heightMeters(flat) - 6.0) < 1e-9);

	HeightTags garage = tags;
	garage.building = "garage";
	UASSERT(std::abs(heightMeters(garage) - 5.0) < 1e-9);

	HeightTags office = tags;
	office.building = "office";
	UASSERT(std::abs(heightMeters(office) - 17.0) < 1e-9);

	HeightTags levels = tags;
	levels.levels = "10";
	UASSERT(std::abs(heightMeters(levels) - 32.0) < 1e-9);

	HeightTags height = levels;
	height.height = "25.5";
	UASSERT(std::abs(heightMeters(height) - 25.5) < 1e-9);

	HeightTags roof = levels;
	roof.roof_levels = "2";
	UASSERT(std::abs(heightMeters(roof) - 36.0) < 1e-9);
}

void TestFmEarthFarOsm::testIsBuilding()
{
	HeightTags tags;
	UASSERT(!isBuilding(tags));
	tags.building = "yes";
	UASSERT(isBuilding(tags));
	tags.building = "no";
	UASSERT(!isBuilding(tags));
	tags.part = "yes";
	UASSERT(isBuilding(tags));
	tags.location = "underground";
	UASSERT(!isBuilding(tags));
	UASSERT(!isTower(tags));
	tags.man_made = "tower";
	UASSERT(isTower(tags));
}

void TestFmEarthFarOsm::testVisibleAtStep()
{
	Footprint outline;
	outline.area = 100.0;
	// Half a cell of 8 nodes is 32 square nodes, half a cell of 16 is 128.
	UASSERT(visibleAtStep(outline, 8, 0.5));
	UASSERT(!visibleAtStep(outline, 16, 0.5));
	outline.always_visible = true;
	UASSERT(visibleAtStep(outline, 64, 0.5));
}

void TestFmEarthFarOsm::testAssembleRings()
{
	// Two open ways sharing an end node close into one ring.
	std::vector<Ring> pieces{Ring{{10, 0, 0}, {11, 10, 0}, {12, 10, 10}},
			Ring{{12, 10, 10}, {13, 0, 10}, {10, 0, 0}}};
	auto rings = assembleRings(std::move(pieces));
	UASSERT(rings.size() == 1);
	UASSERT(rings.front().size() == 5);
	UASSERT(closedRing(rings.front().data(), rings.front().size()));

	// A way that ends at the end of the chain is appended the other way round.
	pieces = {Ring{{20, 0, 0}, {21, 10, 0}, {22, 10, 10}},
			Ring{{20, 0, 0}, {23, 0, 10}, {22, 10, 10}}};
	rings = assembleRings(std::move(pieces));
	UASSERT(rings.size() == 1);
	auto open = rings.front();
	openRing(open);
	UASSERT(open.size() == 4);
	UASSERT(std::abs(ringArea(open.data(), open.size()) - 100.0) < 1e-9);

	// Closed ways are kept as they are, and a way that can not be closed is
	// dropped.
	pieces = {Ring{{30, 0, 0}, {31, 10, 0}, {32, 10, 10}, {33, 0, 10}, {30, 0, 0}},
			Ring{{40, 50, 0}, {41, 60, 0}}};
	rings = assembleRings(std::move(pieces));
	UASSERT(rings.size() == 1);
	UASSERT(rings.front().size() == 5);

	// Three pieces in a scrambled order close into one ring.
	pieces = {Ring{{51, 0, 10}, {52, 0, 0}}, Ring{{52, 0, 0}, {53, 10, 0}, {50, 10, 10}},
			Ring{{50, 10, 10}, {51, 0, 10}}};
	rings = assembleRings(std::move(pieces));
	UASSERT(rings.size() == 1);
	open = rings.front();
	openRing(open);
	UASSERT(open.size() == 4);
	UASSERT(std::abs(ringArea(open.data(), open.size()) - 100.0) < 1e-9);
}

void TestFmEarthFarOsm::testRasterizeRing()
{
	const Ring ring = square(10, 90);
	std::array<std::uint16_t, block_cells> covered{};
	std::size_t count = 0;
	const auto visit = [&](int column, int row) {
		covered[row] |= static_cast<std::uint16_t>(1u << column);
		++count;
	};
	rasterizeRing(ring.data(), ring.size(), 0, 0, 16, visit);
	// Cell centres run through 8, 24, 40, ...; 8 lies outside of the outline.
	UASSERT(count == 25);
	UASSERT((covered[1] & (1u << 1)) != 0);
	UASSERT((covered[1] & (1u << 0)) == 0);
	UASSERT((covered[5] & (1u << 5)) != 0);
	UASSERT(covered[6] == 0);

	// A ring outside of the block fills nothing.
	covered.fill(0);
	count = 0;
	rasterizeRing(ring.data(), ring.size(), 1000, 1000, 16, visit);
	UASSERT(count == 0);

	// Negative coordinates use the same cell centres.
	const Ring negative{{50, -70, -70}, {51, -10, -70}, {52, -10, -10}, {53, -70, -10},
			{50, -70, -70}};
	covered.fill(0);
	count = 0;
	rasterizeRing(negative.data(), negative.size(), -64, -64, 16, visit);
	// Centres -56, -40 and -24 are inside in both directions.
	UASSERT(count == 9);
	UASSERT((covered[0] & (1u << 0)) != 0);
	UASSERT((covered[2] & (1u << 2)) != 0);
	UASSERT(covered[3] == 0);
}

void TestFmEarthFarOsm::testFillTerrain()
{
	Cells cells;
	fillTerrain(0, 0, 0, 4, flat_ground, cells);
	// Cells end at their sampled Y: 0, 4, ... 16 lie below the surface cell 20.
	UASSERT(cells[cellIndex(0, 0, 0)] == Cell::Stone);
	UASSERT(cells[cellIndex(3, 4, 7)] == Cell::Stone);
	UASSERT(cells[cellIndex(0, 5, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(0, 6, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(0, 7, 0)] == Cell::Air);
	UASSERT(cells[cellIndex(15, 15, 15)] == Cell::Air);

	// A surface exactly on a cell edge keeps both neighbouring cells for the
	// client fallback.
	fillTerrain(0, 4, 0, 4, flat_ground, cells);
	UASSERT(cells[cellIndex(0, 3, 0)] == Cell::Stone);
	UASSERT(cells[cellIndex(0, 4, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(0, 5, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(0, 6, 0)] == Cell::Air);

	// A column without elevation data stays open.
	fillTerrain(
			0, 0, 0, 4,
			[](std::int64_t x, std::int64_t) {
				return x == 0 ? std::numeric_limits<double>::quiet_NaN() : 20.0;
			},
			cells);
	UASSERT(cells[cellIndex(0, 0, 0)] == Cell::Air);
	UASSERT(cells[cellIndex(1, 0, 0)] == Cell::Stone);
}

void TestFmEarthFarOsm::testVoxelizeBlock()
{
	Points points;
	std::vector<Footprint> footprints;
	footprints.push_back(footprint(square(10, 30), points, 8.0));
	Cells cells;
	// Step 2: cells of 4 nodes, the block starts at the node 0.
	UASSERT(voxelizeBlock(footprints, points, 0, 0, 0, 4, 0.5, flat_ground, cells));

	// Cell centres 10, 14, 18, 22 and 26 lie inside the outline: columns 2 .. 6.
	// The terrain surface cell is 5, the building stands on it and rises
	// ceil(8 / 4) = 2 cells.
	for (const int cell : {6, 7}) {
		UASSERT(cells[cellIndex(2, cell, 2)] == Cell::Building);
		UASSERT(cells[cellIndex(6, cell, 6)] == Cell::Building);
	}
	UASSERT(cells[cellIndex(3, 8, 3)] == Cell::Air);
	UASSERT(cells[cellIndex(3, 5, 3)] == Cell::Surface);
	UASSERT(cells[cellIndex(3, 4, 3)] == Cell::Stone);
	UASSERT(countCells(cells, Cell::Building) == 25 * 2);
	// Outside of the outline the terrain is untouched.
	UASSERT(cells[cellIndex(1, 6, 3)] == Cell::Surface);
	UASSERT(cells[cellIndex(7, 6, 3)] == Cell::Surface);
	UASSERT(cells[cellIndex(7, 7, 3)] == Cell::Air);

	// A higher building on sloped ground rises from the local terrain.
	Points hill_points;
	std::vector<Footprint> hill;
	hill.push_back(footprint(square(0, 60, 10), hill_points, 12.0));
	UASSERT(voxelizeBlock(
			hill, hill_points, 0, 0, 0, 4, 0.5,
			[](std::int64_t, std::int64_t z) { return 16.0 + z; }, cells));
	// Ground 16 on z = 0: surface cell 4, building cells 5 .. 7.
	UASSERT(cells[cellIndex(3, 3, 0)] == Cell::Stone);
	UASSERT(cells[cellIndex(3, 4, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(3, 5, 0)] == Cell::Building);
	UASSERT(cells[cellIndex(3, 7, 0)] == Cell::Building);
	UASSERT(cells[cellIndex(3, 8, 0)] == Cell::Air);
	// Ground 44 on z = 28: surface cell 11, building cells 12 .. 14.
	UASSERT(cells[cellIndex(3, 11, 7)] == Cell::Surface);
	UASSERT(cells[cellIndex(3, 12, 7)] == Cell::Building);
	UASSERT(cells[cellIndex(3, 14, 7)] == Cell::Building);
	UASSERT(cells[cellIndex(3, 15, 7)] == Cell::Air);
	// Ground 76 on z = 60 lies above the block.
	UASSERT(cells[cellIndex(3, 15, 15)] == Cell::Stone);

	// An outline that is too small for the step leaves only terrain behind.
	Points small_points;
	std::vector<Footprint> small;
	small.push_back(footprint(square(12, 16), small_points, 8.0));
	UASSERT(!voxelizeBlock(small, small_points, 0, 0, 0, 16, 0.5, flat_ground, cells));
	UASSERT(countCells(cells, Cell::Building) == 0);
	UASSERT(cells[cellIndex(0, 1, 0)] == Cell::Surface);

	// The same outline is kept at a fine step and occupies its centre column.
	UASSERT(voxelizeBlock(small, small_points, 0, 0, 0, 4, 0.5, flat_ground, cells));
	UASSERT(cells[cellIndex(3, 6, 3)] == Cell::Building);
	UASSERT(cells[cellIndex(3, 7, 3)] == Cell::Building);
	UASSERT(cells[cellIndex(3, 8, 3)] == Cell::Air);
	UASSERT(cells[cellIndex(4, 6, 4)] == Cell::Surface);
	UASSERT(countCells(cells, Cell::Building) == 2);
}

void TestFmEarthFarOsm::testThinOutlineKeepsOneCell()
{
	// A strip between two cell centre rows has no cell centre inside, but is
	// large enough for the step. It occupies the cell around its centre.
	const Ring strip{
			{60, 100, 34}, {61, 148, 34}, {62, 148, 37}, {63, 100, 37}, {60, 100, 34}};
	Points points;
	std::vector<Footprint> thin;
	thin.push_back(footprint(strip, points, 20.0));
	Cells cells;
	const auto flat = [](std::int64_t, std::int64_t) { return 0.0; };
	// Cells of 16 nodes with centres at 104, 120, 136 and rows 8, 24, 40.
	UASSERT(voxelizeBlock(thin, points, 96, -16, 0, 16, 0.5, flat, cells));
	// The centre of the strip is (124, 35): column 1, row 2.
	UASSERT(cells[cellIndex(1, 2, 2)] == Cell::Building);
	// The terrain surface cell is 1, the building rises ceil(20 / 16) = 2 cells.
	UASSERT(cells[cellIndex(1, 3, 2)] == Cell::Building);
	UASSERT(cells[cellIndex(1, 1, 2)] == Cell::Surface);
	UASSERT(cells[cellIndex(1, 4, 2)] == Cell::Air);
	UASSERT(countCells(cells, Cell::Building) == 2);

	// Below the size limit of the step the strip disappears.
	UASSERT(!voxelizeBlock(thin, points, 96, -16, 0, 16, 1.0, flat, cells));
	UASSERT(countCells(cells, Cell::Building) == 0);
}

void TestFmEarthFarOsm::testRoadRank()
{
	UASSERTEQ(int, roadRank("service").value_or(99), 0);
	UASSERTEQ(int, roadRank("residential").value_or(99), 1);
	UASSERTEQ(int, roadRank("tertiary_link").value_or(99), 2);
	UASSERTEQ(int, roadRank("secondary").value_or(99), 3);
	UASSERTEQ(int, roadRank("primary_link").value_or(99), 4);
	UASSERTEQ(int, roadRank("motorway").value_or(99), 5);
	UASSERT(!roadRank("footway").has_value());
	UASSERT(!roadRank("proposed").has_value());
	UASSERT(!roadRank("").has_value());

	// Finer street grids are left out at coarser steps.
	UASSERTEQ(int, minRoadRank(1), 1);
	UASSERTEQ(int, minRoadRank(2), 1);
	UASSERTEQ(int, minRoadRank(3), 2);
	UASSERTEQ(int, minRoadRank(4), 3);
	UASSERTEQ(int, minRoadRank(5), 4);
	UASSERTEQ(int, minRoadRank(6), 4);
	UASSERTEQ(int, minRoadRank(7), 5);

	HeightTags tags;
	tags.highway = "residential";
	UASSERT(drawableRoadRank(tags).has_value());
	tags.tunnel = "yes";
	UASSERT(!drawableRoadRank(tags).has_value());
	tags.tunnel = "no";
	UASSERT(drawableRoadRank(tags).has_value());
	tags.area = "yes";
	UASSERT(!drawableRoadRank(tags).has_value());
	tags.area = {};
	UASSERT(!isLitRoad(tags));
	tags.lit = "no";
	UASSERT(!isLitRoad(tags));
	tags.lit = "yes";
	UASSERT(isLitRoad(tags));
}

void TestFmEarthFarOsm::testRasterizeLine()
{
	std::array<std::uint16_t, block_cells> covered{};
	std::size_t count = 0;
	const auto visit = [&](int, int) { ++count; };

	// A horizontal line along the middle of row 2 covers exactly that row.
	const std::int64_t origin = 0;
	const std::int64_t cell = 16;
	covered.fill(0);
	count = 0;
	rasterizeLine(2, 40, 250, 40, origin, origin, cell, covered, visit);
	UASSERT(count == 16);
	UASSERT(covered[2] == 0xffff);
	for (int row = 0; row < block_cells; ++row)
		if (row != 2)
			UASSERT(covered[row] == 0);

	// A diagonal through cell corners stays one cell wide.
	covered.fill(0);
	count = 0;
	rasterizeLine(4, 4, 252, 252, origin, origin, cell, covered, visit);
	UASSERT(count == 16);
	for (int row = 0; row < block_cells; ++row)
		UASSERT(covered[row] == (1u << row));

	// A line on a cell border lies in the upper cell.
	covered.fill(0);
	count = 0;
	rasterizeLine(0, 48, 256, 48, origin, origin, cell, covered, visit);
	UASSERT(count == 16);
	UASSERT(covered[3] == 0xffff);
	UASSERT(covered[2] == 0);

	// Cells are reported once per polyline, even when segments share an end.
	covered.fill(0);
	count = 0;
	rasterizeLine(2, 40, 100, 40, origin, origin, cell, covered, visit);
	rasterizeLine(100, 40, 250, 40, origin, origin, cell, covered, visit);
	UASSERT(count == 16);

	// A line outside of the block fills nothing.
	covered.fill(0);
	count = 0;
	rasterizeLine(300, 300, 400, 300, origin, origin, cell, covered, visit);
	UASSERT(count == 0);
}

void TestFmEarthFarOsm::testVoxelizeRoads()
{
	Points points;
	std::vector<Road> roads;
	const auto line = [&](std::int32_t from_x, std::int32_t from_z, std::int32_t to_x,
							  std::int32_t to_z, std::uint8_t rank, bool lit) {
		Road road;
		road.min_x = std::min(from_x, to_x);
		road.max_x = std::max(from_x, to_x);
		road.min_z = std::min(from_z, to_z);
		road.max_z = std::max(from_z, to_z);
		road.first = static_cast<std::uint32_t>(points.size());
		road.count = 2;
		road.rank = rank;
		road.lit = lit;
		points.push_back(Point{1, from_x, from_z});
		points.push_back(Point{2, to_x, to_z});
		roads.push_back(road);
	};
	// Ground 22 lies between the cells 5 and 6 at cells of 4 nodes.
	const auto ground = [](std::int64_t, std::int64_t) { return 22.0; };
	Cells cells;

	// The road runs through the cells 2 .. 12 of its row.
	line(10, 30, 50, 30, 1, false);
	fillTerrain(0, 0, 0, 4, ground, cells);
	UASSERT(voxelizeRoads(
			roads, points, 0, 0, 0, 4, minRoadRank(2), false, ground, cells));
	UASSERT(cells[cellIndex(2, 5, 7)] == Cell::Road);
	UASSERT(cells[cellIndex(12, 5, 7)] == Cell::Road);
	UASSERT(cells[cellIndex(1, 5, 7)] == Cell::Surface);
	UASSERT(cells[cellIndex(13, 5, 7)] == Cell::Surface);
	// Without the surface in the cell above the ground, only the cell that
	// contains the ground is painted.
	UASSERT(cells[cellIndex(3, 6, 7)] == Cell::Surface);
	UASSERT(countCells(cells, Cell::Road) == 11);

	// At step 4 the residential road is too minor to be drawn.
	fillTerrain(0, 0, 0, 4, ground, cells);
	UASSERT(!voxelizeRoads(
			roads, points, 0, 0, 0, 4, minRoadRank(4), false, ground, cells));
	UASSERT(countCells(cells, Cell::Road) == 0);

	// With the surface in the cell above the ground the road moves up with it.
	fillTerrain(0, 0, 0, 4, ground, cells);
	UASSERT(voxelizeRoads(
			roads, points, 0, 0, 0, 4, minRoadRank(2), true, ground, cells));
	UASSERT(cells[cellIndex(3, 6, 7)] == Cell::Road);
	UASSERT(cells[cellIndex(3, 5, 7)] == Cell::Surface);
	UASSERT(countCells(cells, Cell::Road) == 11);

	// A road under a building does not replace the building. The building covers
	// the columns 0 .. 7, the road runs through the columns 2 .. 12.
	Points building_points;
	std::vector<Footprint> footprints;
	footprints.push_back(footprint(square(0, 31, 10), building_points, 12.0));
	UASSERT(voxelizeBlock(footprints, building_points, 0, 0, 0, 4, 0.5, ground, cells));
	UASSERT(voxelizeRoads(
			roads, points, 0, 0, 0, 4, minRoadRank(2), true, ground, cells));
	for (int y = 6; y <= 8; ++y)
		UASSERT(cells[cellIndex(3, y, 7)] == Cell::Building);
	UASSERT(cells[cellIndex(2, 6, 7)] == Cell::Building);
	UASSERT(cells[cellIndex(8, 6, 7)] == Cell::Road);
	UASSERT(cells[cellIndex(12, 6, 7)] == Cell::Road);
	UASSERT(countCells(cells, Cell::Road) == 5);
}

void TestFmEarthFarOsm::testLightThin()
{
	// A share kept at a coarse step divides the share of every finer step, so a
	// kept light stays kept when the view changes to a finer step.
	for (int step = 3; step < 14; ++step)
		UASSERT(lightThin(step + 1) == lightThin(step) * 2);
	for (int step = 1; step < 14; ++step)
		UASSERT(lightThin(step + 1) % lightThin(step) == 0);
	// Every light is kept up to step 3, then half of them per step.
	UASSERTEQ(std::uint64_t, lightThin(1), 1);
	UASSERTEQ(std::uint64_t, lightThin(3), 1);
	UASSERTEQ(std::uint64_t, lightThin(4), 2);
	UASSERTEQ(std::uint64_t, lightThin(7), 16);

	// The hash only depends on the position.
	UASSERTEQ(std::uint64_t, lightHash(12, -34), lightHash(12, -34));
	UASSERT(lightHash(12, -34) != lightHash(-34, 12));

	std::vector<FarLight> lights;
	for (std::int64_t i = 0; i < 600; ++i)
		lights.push_back(FarLight{i * 7, 3, i * 3, 14, false});
	limitLights(lights);
	UASSERTEQ(size_t, lights.size(), lights_per_block);
}

void TestFmEarthFarOsm::testCollectLights()
{
	Points points;
	std::vector<Footprint> footprints;
	std::vector<Road> roads;
	std::vector<Lamp> lamps;
	// One metre is one node here.
	const auto ground = [](std::int64_t, std::int64_t) { return 20.0; };
	std::vector<FarLight> lights;
	const auto collect = [&](int step) {
		lights.clear();
		collectLights(footprints, roads, lamps, points, 0, 0, 4, 0.5, minRoadRank(step),
				step, 1.0, 1.0, ground, lights);
		return lights;
	};

	// A mapped street lamp floats five metres above the ground.
	lamps.push_back(Lamp{40, 40});
	lights = collect(1);
	UASSERTEQ(size_t, lights.size(), 1);
	UASSERTEQ(std::int64_t, lights.front().y, 25);
	UASSERT(!lights.front().building);
	UASSERT(lights.front().level > 0);

	// A lamp outside of the block is not collected.
	lights = collect(1);
	UASSERTEQ(size_t, lights.size(), 1);
	lamps.push_back(Lamp{400, 40});
	lights = collect(1);
	UASSERTEQ(size_t, lights.size(), 1);
	lamps.clear();

	// Street lights along a lit road come every 25 metres.
	Road road;
	road.min_x = road.min_z = 0;
	road.max_x = road.max_z = 56;
	road.first = 0;
	road.count = 2;
	road.rank = 1;
	road.lit = true;
	points.push_back(Point{1, 0, 40});
	points.push_back(Point{2, 56, 40});
	roads.push_back(road);
	lights = collect(1);
	UASSERTEQ(size_t, lights.size(), 2);
	for (const auto &light : lights)
		UASSERTEQ(std::int64_t, light.y, 25);
	UASSERTEQ(std::int64_t, lights.front().x, 25);
	UASSERTEQ(std::int64_t, lights.back().x, 50);

	// An unlit or too minor road gets no street lights.
	roads.front().lit = false;
	UASSERT(collect(1).empty());
	roads.front().lit = true;
	UASSERT(collect(3).empty());

	// A building gets one light just above its roof.
	roads.clear();
	footprints.push_back(footprint(square(8, 24, 10), points, 8.0));
	lights = collect(1);
	UASSERTEQ(size_t, lights.size(), 1);
	UASSERT(lights.front().building);
	UASSERTEQ(std::int64_t, lights.front().x, 16);
	UASSERTEQ(std::int64_t, lights.front().z, 16);
	UASSERTEQ(std::int64_t, lights.front().y, 29);

	// Lights kept at a coarse step are also kept at every finer step.
	footprints.clear();
	for (std::int64_t x = 0; x < block_cells; ++x)
		for (std::int64_t z = 0; z < block_cells; ++z)
			lamps.push_back(Lamp{
					static_cast<std::int32_t>(x * 4), static_cast<std::int32_t>(z * 4)});
	const auto fine = collect(3);
	const auto middle = collect(4);
	const auto coarse = collect(5);
	UASSERTEQ(size_t, fine.size(), 256);
	UASSERT(middle.size() < fine.size());
	UASSERT(coarse.size() < middle.size());
	const auto same = [](const FarLight &a, const FarLight &b) {
		return a.x == b.x && a.z == b.z;
	};
	for (const auto &light : coarse)
		UASSERT(std::find_if(middle.begin(), middle.end(), [&](const FarLight &other) {
			return same(light, other);
		}) != middle.end());
	for (const auto &light : middle)
		UASSERT(std::find_if(fine.begin(), fine.end(), [&](const FarLight &other) {
			return same(light, other);
		}) != fine.end());
}

void TestFmEarthFarOsm::testAirportAndWaterTags()
{
	HeightTags tags;
	// Only runways and taxiways are linear airport strips, with default widths.
	UASSERT(!airportStripWidth(tags).has_value());
	tags.aeroway = "runway";
	UASSERTEQ(double, airportStripWidth(tags).value_or(0.0), 45.0);
	tags.width = "60";
	UASSERTEQ(double, airportStripWidth(tags).value_or(0.0), 60.0);
	tags.aeroway = "taxiway";
	tags.width = {};
	UASSERTEQ(double, airportStripWidth(tags).value_or(0.0), 23.0);
	tags.aeroway = "aerodrome";
	UASSERT(!airportStripWidth(tags).has_value());

	// Terminals and hangars are buildings, control towers are towers.
	tags.aeroway = "terminal";
	UASSERT(isBuilding(tags));
	UASSERT(!isTower(tags));
	UASSERTEQ(double, heightMeters(tags), 17.0);
	tags.aeroway = "hangar";
	UASSERT(isBuilding(tags));
	tags.aeroway = "tower";
	UASSERT(isTower(tags));
	UASSERT(!isBuilding(tags));
	UASSERTEQ(double, heightMeters(tags), 30.0);
	tags.aeroway = "apron";
	UASSERT(isPavedArea(tags));
	UASSERT(!isWaterArea(tags));
	tags.aeroway = {};

	// Linear waterways are ranked like roads: rivers stay, ditches are minor.
	tags.waterway = "river";
	const auto river = waterwayLine(tags);
	UASSERT(river.has_value());
	UASSERTEQ(int, river->first, 5);
	UASSERTEQ(double, river->second, 30.0);
	tags.waterway = "stream";
	UASSERTEQ(int, waterwayLine(tags)->first, 1);
	tags.waterway = "ditch";
	UASSERTEQ(int, waterwayLine(tags)->first, 0);
	// Culverted waterways are tunnels.
	tags.tunnel = "yes";
	UASSERT(!waterwayLine(tags).has_value());
	tags.tunnel = {};
	tags.waterway = "riverbank";
	UASSERT(!waterwayLine(tags).has_value());

	// Water areas.
	tags.waterway = {};
	UASSERT(!isWaterArea(tags));
	tags.natural = "water";
	UASSERT(isWaterArea(tags));
	tags.natural = {};
	tags.waterway = "riverbank";
	UASSERT(isWaterArea(tags));
	tags.waterway = "dock";
	UASSERT(isWaterArea(tags));
	tags.waterway = {};
	tags.landuse = "reservoir";
	UASSERT(isWaterArea(tags));
	tags.landuse = "basin";
	UASSERT(isWaterArea(tags));
	tags.landuse = "forest";
	UASSERT(!isWaterArea(tags));
	tags.landuse = {};
	// A river mapped as an area is an area, not a line.
	tags.waterway = "river";
	UASSERT(!isWaterArea(tags));
	tags.area = "yes";
	UASSERT(isWaterArea(tags));

	// Vehicle traffic lights and signalled pedestrian crossings are far lights,
	// like mapped street lamps.
	tags = HeightTags{};
	UASSERT(!isTrafficSignal(tags));
	tags.highway = "traffic_signals";
	UASSERT(isTrafficSignal(tags));
	tags.highway = {};
	tags.crossing = "traffic_signals";
	UASSERT(isTrafficSignal(tags));
	tags.crossing = {};
	tags.crossing_signals = "yes";
	UASSERT(isTrafficSignal(tags));
	tags.crossing_signals = "no";
	UASSERT(!isTrafficSignal(tags));
}

void TestFmEarthFarOsm::testPaintStripsAndAreas()
{
	// Cells of 16 nodes with ground 22, which lies between the surface cells 1 and 2.
	// Without rounding up, only the cell containing the ground (y = 1) is painted.
	const auto ground = [](std::int64_t, std::int64_t) { return 22.0; };
	Cells cells;

	// Shared point list: the river polyline first, then the lake ring.
	const Ring lake = square(16, 240);
	Points points{{1, 0, 40}, {2, 255, 40}};
	points.insert(points.end(), lake.begin(), lake.end());

	const auto paint = [&](const std::vector<Road> &roads, Line kind,
							   const std::vector<Footprint> &areas, Cell colour) {
		fillTerrain(0, 0, 0, 16, ground, cells);
		const bool painted_roads =
				voxelizeRoads(roads, points, 0, 0, 0, 16, 0, false, ground, cells, kind);
		const bool painted_areas = voxelizeAreas(
				areas, points, 0, 0, 0, 16, 0.5, false, ground, cells, colour);
		return painted_roads || painted_areas;
	};

	// A river 40 metres wide (half width 20) runs along z = 40 through rows 1 .. 3
	// as a water band.
	std::vector<Road> roads(1);
	roads.front().min_x = 0;
	roads.front().max_x = 255;
	roads.front().min_z = roads.front().max_z = 40;
	roads.front().first = 0;
	roads.front().count = 2;
	roads.front().rank = 5;
	roads.front().half_width = 20.0f;
	roads.front().kind = Line::Water;
	UASSERT(paint(roads, Line::Water, {}, Cell::Water));
	UASSERT(cells[cellIndex(5, 1, 1)] == Cell::Water);
	UASSERT(cells[cellIndex(5, 1, 2)] == Cell::Water);
	UASSERT(cells[cellIndex(5, 1, 3)] == Cell::Water);
	UASSERT(cells[cellIndex(5, 1, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(5, 2, 2)] == Cell::Surface);
	UASSERT(countCells(cells, Cell::Water) == 48);

	// The same line is not drawn when another kind is requested.
	UASSERT(!paint(roads, Line::Road, {}, Cell::Road));
	UASSERT(countCells(cells, Cell::Water) == 0);

	// A strip without a width is drawn as a line one cell wide.
	roads.front().kind = Line::Strip;
	roads.front().half_width = 0.0f;
	UASSERT(paint(roads, Line::Strip, {}, Cell::Road));
	UASSERT(cells[cellIndex(2, 1, 2)] == Cell::Road);
	UASSERT(countCells(cells, Cell::Road) == 16);

	// A lake paints its whole area, a pond smaller than half a cell is left out.
	std::vector<Footprint> areas(1);
	areas.front().first = 2;
	areas.front().count = static_cast<std::uint32_t>(lake.size());
	areas.front().min_x = areas.front().min_z = 16;
	areas.front().max_x = areas.front().max_z = 240;
	areas.front().area = 50000.0;
	UASSERT(paint({}, Line::Water, areas, Cell::Water));
	UASSERT(cells[cellIndex(1, 1, 1)] == Cell::Water);
	UASSERT(cells[cellIndex(14, 1, 14)] == Cell::Water);
	UASSERT(cells[cellIndex(0, 1, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(8, 2, 8)] == Cell::Surface);
	// Centres 24 .. 232 lie inside the outline: columns 1 .. 14 in both directions.
	UASSERT(countCells(cells, Cell::Water) == 196);

	areas.front().area = 100.0;
	UASSERT(!paint({}, Line::Water, areas, Cell::Water));
	UASSERT(countCells(cells, Cell::Water) == 0);

	// An airport apron is paved, not water.
	areas.front().area = 50000.0;
	UASSERT(paint({}, Line::Water, areas, Cell::Road));
	UASSERT(cells[cellIndex(8, 1, 8)] == Cell::Road);
	UASSERT(countCells(cells, Cell::Water) == 0);
}

void TestFmEarthFarOsm::testStorableNodeName()
{
	// Registered nodes of a game are stored with their real name.
	UASSERT(storableNodeName("default:stone"));
	UASSERT(storableNodeName("arnis:stone_bricks"));
	// Unregistered slots and the built-in placeholders are drawn as unknown
	// nodes on the client, so they must never be written into a far block.
	UASSERT(!storableNodeName(""));
	UASSERT(!storableNodeName("unknown"));
	UASSERT(!storableNodeName("ignore"));
	UASSERT(!storableNodeName("air"));
}

void TestFmEarthFarOsm::testLandCover()
{
	HeightTags tags;
	// Nothing is plain climate terrain.
	UASSERT(!landCover(tags).has_value());

	// Forests.
	tags.natural = "wood";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Forest));
	tags.natural = {};
	tags.landuse = "forest";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Forest));
	tags.landuse = "orchard";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Forest));

	// Fields.
	tags.landuse = "farmland";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Field));
	tags.landuse = "vineyard";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Field));

	// Open grass land and parks.
	tags.landuse = "meadow";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Grass));
	tags.landuse = {};
	tags.natural = "grassland";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Grass));
	tags.natural = {};
	tags.leisure = "park";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Grass));

	// Sand, rock and ice.
	tags.leisure = {};
	tags.natural = "desert";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Sand));
	tags.natural = "sand";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Sand));
	tags.natural = "bare_rock";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Rock));
	tags.natural = "glacier";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Ice));
	tags.natural = "ice";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Ice));
	tags.natural = "snow";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Snow));

	// A closed area can carry only a surface tag.
	tags.natural = {};
	tags.surface = "sand";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Sand));
	tags.surface = "snow";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Snow));
	tags.surface = "ice";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Ice));
	tags.surface = "grass";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Grass));
	tags.surface = "dirt";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Bare));
	tags.surface = "gravel";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Rock));
	tags.surface = "asphalt";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Urban));
	// A more specific land use wins over the surface tag.
	tags.surface = "sand";
	tags.landuse = "forest";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Forest));
	tags.landuse = {};
	tags.surface = {};

	// Built-up zones.
	tags.natural = {};
	tags.landuse = "residential";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Urban));
	tags.landuse = "industrial";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Urban));
	tags.landuse = "retail";
	UASSERTEQ(int, static_cast<int>(*landCover(tags)), static_cast<int>(Cell::Urban));

	// Water is not land cover.
	tags.landuse = "reservoir";
	UASSERT(!landCover(tags).has_value());

	// Only land cover cells count as land.
	UASSERT(!isLandCell(Cell::Water));
	UASSERT(!isLandCell(Cell::Building));
	UASSERT(isLandCell(Cell::Urban));
	UASSERT(isLandCell(Cell::Ice));
	UASSERT(isLandCell(Cell::Snow));

	// The priority grows from built-up zones to ice, so a later kind wins.
	UASSERT(Cell::Urban < Cell::Bare);
	UASSERT(Cell::Bare < Cell::Grass);
	UASSERT(Cell::Grass < Cell::Field);
	UASSERT(Cell::Field < Cell::Forest);
	UASSERT(Cell::Forest < Cell::Sand);
	UASSERT(Cell::Sand < Cell::Rock);
	UASSERT(Cell::Rock < Cell::Ice);
	UASSERT(Cell::Ice < Cell::Snow);
}

void TestFmEarthFarOsm::testVoxelizeLand()
{
	// Cells of 16 nodes with ground 22, which lies between the surface cells 1 and 2.
	const auto ground = [](std::int64_t, std::int64_t) { return 22.0; };
	Cells cells;
	Points points;
	std::vector<LandArea> areas;
	const auto paint = [&](bool round_up) {
		fillTerrain(0, 0, 0, 16, ground, cells);
		return voxelizeLand(areas, points, 0, 0, 0, 16, 0.5, round_up, ground, cells);
	};
	const auto add = [&](const Ring &ring, Cell kind) {
		LandArea area;
		area.kind = kind;
		area.ring = footprint(ring, points, 0.0);
		areas.push_back(area);
	};

	// A forest paints the cells inside its outline on the surface cell.
	add(square(16, 240), Cell::Forest);
	sortLandAreas(areas);
	UASSERT(paint(false));
	UASSERT(cells[cellIndex(1, 1, 1)] == Cell::Forest);
	UASSERT(cells[cellIndex(14, 1, 14)] == Cell::Forest);
	UASSERT(cells[cellIndex(0, 1, 0)] == Cell::Surface);
	UASSERT(cells[cellIndex(1, 2, 1)] == Cell::Surface);
	// Centres 24 .. 232 lie inside the outline: columns 1 .. 14 in both directions.
	UASSERT(countCells(cells, Cell::Forest) == 196);

	// With the surface in the cell above the ground the forest moves up with it.
	UASSERT(paint(true));
	UASSERT(cells[cellIndex(1, 2, 1)] == Cell::Forest);
	UASSERT(cells[cellIndex(1, 1, 1)] == Cell::Surface);
	UASSERT(countCells(cells, Cell::Forest) == 196);

	// A smaller forest inside a larger built-up zone wins: it is painted first and
	// the zone only fills the remaining surface cells.
	areas.clear();
	add(square(16, 240, 10), Cell::Urban);
	add(square(64, 112, 20), Cell::Forest);
	sortLandAreas(areas);
	UASSERT(paint(false));
	UASSERT(cells[cellIndex(1, 1, 1)] == Cell::Urban);
	UASSERT(cells[cellIndex(5, 1, 5)] == Cell::Forest);
	// The forest covers the columns 4 .. 6 in both directions.
	UASSERT(countCells(cells, Cell::Forest) == 9);
	UASSERT(countCells(cells, Cell::Urban) == 196 - 9);

	// A field inside a forest keeps the forest where both claim a cell, because the
	// higher priority kind is painted first.
	areas.clear();
	add(square(16, 240, 10), Cell::Forest);
	add(square(64, 112, 20), Cell::Field);
	sortLandAreas(areas);
	UASSERT(paint(false));
	UASSERT(cells[cellIndex(5, 1, 5)] == Cell::Forest);
	UASSERT(countCells(cells, Cell::Field) == 0);

	// An area smaller than half a cell is left out: 8 by 8 nodes are 64 square
	// nodes, half a cell of 16 nodes are 128.
	areas.clear();
	add(square(8, 16), Cell::Forest);
	sortLandAreas(areas);
	UASSERT(!paint(false));
	UASSERT(countCells(cells, Cell::Forest) == 0);
}

void TestFmEarthFarOsm::testCacheInfo()
{
	// The rules of a cache are stored in the standard PBF header generator
	// string, without locale dependent number formatting.
	const auto wanted = defaultCacheInfo();
	const auto text = cacheGenerator(wanted);
	const auto info = cacheParseGenerator(text);
	UASSERT(info.has_value());
	UASSERT(sameCacheInfo(*info, wanted));

	UASSERT(!cacheParseGenerator("other generator").has_value());

	auto other = wanted;
	other.version = cache_version + 1;
	UASSERT(!cacheParseGenerator(cacheGenerator(other)).has_value());
	other = wanted;
	other.roads = cache_step_max + 1;
	UASSERT(!cacheParseGenerator(cacheGenerator(other)).has_value());
	UASSERT(!cacheParseGenerator(
			"freeminer-far-osm-cache-v8 max_step=99 min_cells_milli=500 "
			"buildings=12 roads=12 lights=11 airports=13 water=15 landcover=15")
					 .has_value());

	// Feature limits cap the stored feature bucket. Buildings and roads also
	// survive while their lights are used, even if their own drawing limit is
	// lower.
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::Building), 12);
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::Road), 12);
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::Lamp), 11);
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::WaterArea), 15);
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::Strip), 13);
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::LandForest), 15);
	UASSERTEQ(int, cacheLimitFor(wanted, Feature::LandSnow), 15);
	UASSERT(isAreaFeature(Feature::LandSnow));
	const auto snow = featureFromName("land_snow");
	UASSERT(snow.has_value());
	UASSERTEQ(int, static_cast<int>(*snow), static_cast<int>(Feature::LandSnow));

	auto lights_only = wanted;
	lights_only.buildings = 1;
	lights_only.roads = 0;
	lights_only.lights = 11;
	UASSERTEQ(int, cacheLimitFor(lights_only, Feature::Building), 11);
	UASSERTEQ(int, cacheLimitFor(lights_only, Feature::Road), 11);

	auto disabled = wanted;
	disabled.roads = 0;
	disabled.lights = 0;
	UASSERTEQ(int, cacheLimitFor(disabled, Feature::Road), 0);
}

void TestFmEarthFarOsm::testBuildCache()
{
	// A real 1 degree grid file from the local cache. The test is skipped when it
	// is not there.
	const std::string cache = porting::path_cache + DIR_DELIM + "earth" + DIR_DELIM;
	const std::string grid = cache + "N40E074-latest.osm.pbf";
	if (!std::filesystem::exists(grid))
		return;

	// The tile origin of N40E074 is lat 40, lon -74.
	Projection projection;
	projection.center_x = -73.5;
	projection.center_z = 40.5;
	const std::string out = cache + "far_osm_test";
	std::filesystem::remove_all(out);

	CacheStats stats;
	std::string error;
	UASSERT(buildFarOsmCache(
			grid, projection, 40.0, -74.0, defaultCacheInfo(), out, &stats, &error));
	UASSERT(std::filesystem::is_directory(out));
	UASSERT(stats.features > 0);
	UASSERT(stats.points > 0);
	UASSERT(stats.bytes > 0);

	// The build writes the base level only. Coarser levels are derived on demand
	// from the previous one.
	const auto dir = std::filesystem::path(out);
	const auto level1 = dir / cacheStepFileName(1);
	UASSERT(std::filesystem::exists(level1));
	UASSERT(!std::filesystem::exists(dir / cacheStepFileName(2)));

	// The header of the base level records the rules the cache was built with.
	const auto info = readCacheInfo(level1.string());
	UASSERT(info.has_value());
	UASSERT(sameCacheInfo(*info, defaultCacheInfo()));

	Tile base;
	UASSERT(readFarOsmCache(level1.string(), projection, base));
	UASSERT(!base.points.empty());
	UASSERT(!base.footprints.empty());

	// Derive the requested level by filtering the previous one. The levels are
	// cumulative, so a coarser level never has more points than the finer one.
	std::size_t points = base.points.size();
	constexpr std::uint8_t required = 7;
	for (std::uint8_t level = 2; level <= required; ++level) {
		UASSERT(deriveFarOsmCacheLevel(out, level, projection, &stats, &error));
		const auto path = dir / cacheStepFileName(level);
		UASSERT(std::filesystem::exists(path));
		Tile tile;
		UASSERT(readFarOsmCache(path.string(), projection, tile));
		UASSERT(!tile.points.empty());
		UASSERT(tile.max_x >= tile.min_x);
		UASSERT(tile.max_z >= tile.min_z);
		if (level == 2)
			UASSERT(!tile.footprints.empty());
		UASSERT(tile.points.size() <= points);
		points = tile.points.size();
	}
	UASSERT(std::filesystem::file_size(dir / cacheStepFileName(required)) <=
			std::filesystem::file_size(level1));

	std::filesystem::remove_all(out);
}

void TestFmEarthFarOsm::testLightPools()
{
	// One metre is one node here, and the ground is flat at 20.
	const auto ground = [](std::int64_t, std::int64_t) { return 20.0; };
	std::array<std::uint8_t, block_volume> night_light{};

	// A street lamp lights the air around it, a building light does not.
	std::vector<FarLight> lights{
			FarLight{32, 25, 32, 14, false},
			FarLight{56, 29, 56, 11, true},
	};
	// Cells of 4 nodes: the lamp pool of 12 metres is 3 cells wide.
	collectLightPools(lights, 0, 0, 0, 4, 1.0, 1.0, false, ground, night_light);

	// The air above the surface cell (which holds the ground at 20) is lit.
	UASSERT(night_light[cellIndex(8, 6, 8)] > 0);
	UASSERT(night_light[cellIndex(8, 7, 8)] > 0);
	// The level falls off from the lamp.
	UASSERT(night_light[cellIndex(8, 6, 8)] >= night_light[cellIndex(11, 6, 8)]);
	// Outside of the pool it stays dark.
	UASSERT(night_light[cellIndex(8, 6, 12)] == 0);
	UASSERT(night_light[cellIndex(0, 6, 0)] == 0);
	// The building light casts no pool.
	UASSERT(night_light[cellIndex(14, 8, 14)] == 0);

	// At a coarse step the pool is smaller than a cell and lights only the lamp's
	// own column, dimmer.
	std::fill(night_light.begin(), night_light.end(), 0);
	collectLightPools(lights, 0, 0, 0, 16, 1.0, 1.0, false, ground, night_light);
	UASSERT(night_light[cellIndex(2, 2, 2)] > 0);
	UASSERT(night_light[cellIndex(2, 2, 2)] < 14);
	UASSERT(night_light[cellIndex(3, 2, 3)] == 0);

	// Without lights there is no pool.
	std::fill(night_light.begin(), night_light.end(), 0);
	collectLightPools({}, 0, 0, 0, 4, 1.0, 1.0, false, ground, night_light);
	for (const auto level : night_light)
		UASSERTEQ(int, level, 0);

	// Solid cells borrow the strongest light of their immediate neighbours.
	std::array<std::uint8_t, block_volume> around{};
	around[cellIndex(2, 2, 2)] = 9;
	UASSERTEQ(int, nearbyNightLight(around, 2, 1, 2), 9);
	UASSERTEQ(int, nearbyNightLight(around, 3, 2, 2), 9);
	UASSERTEQ(int, nearbyNightLight(around, 2, 2, 2), 9);
	UASSERTEQ(int, nearbyNightLight(around, 0, 0, 0), 0);

	// Building lights are as bright as the near light sources they stand in for.
	Footprint footprint;
	footprint.min_x = footprint.max_x = 8;
	footprint.min_z = footprint.max_z = 8;
	footprint.height = 10.0;
	std::vector<FarLight> building_lights;
	collectLights({footprint}, {}, {}, {}, 0, 0, 16, 0.5, 0, 1, 1.0, 1.0, ground,
			building_lights);
	UASSERTEQ(size_t, building_lights.size(), 1);
	UASSERTEQ(int, building_lights[0].level, building_light_level);
	UASSERT(building_lights[0].building);
}

void TestFmEarthFarOsm::testSimplifyPolyline()
{
	std::vector<PlanarPoint> line{{0, 0}, {1, 0.1}, {2, -0.1}, {3, 0}, {4, 0}};
	const auto line_indices = simplifyPolylineIndices(line, 0.5, false, 2);
	UASSERT(line_indices.size() < line.size());
	UASSERTEQ(size_t, line_indices.front(), 0);
	UASSERTEQ(size_t, line_indices.back(), line.size() - 1);

	// A real corner survives.
	std::vector<PlanarPoint> corner{{0, 0}, {1, 0}, {1, 1}, {2, 1}};
	const auto corner_indices = simplifyPolylineIndices(corner, 0.2, false, 2);
	UASSERT(std::find(corner_indices.begin(), corner_indices.end(), 1) !=
			corner_indices.end());
	UASSERT(std::find(corner_indices.begin(), corner_indices.end(), 2) !=
			corner_indices.end());

	// A ring never collapses below three points.
	std::vector<PlanarPoint> ring{{0, 0}, {10, 0}, {10, 10}, {0, 10}};
	const auto ring_indices = simplifyPolylineIndices(ring, 100.0, true, 3);
	UASSERTEQ(size_t, ring_indices.size(), ring.size());
}
