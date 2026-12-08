// SPDX-License-Identifier: LGPL-2.1-or-later
#include "test.h"
#include "fm_mapgen_settings.h"
#include "mapgen/fm_dungeon_layout.h"
#include "mapgen/mapgen_v7.h"
#include "mapgen/mapgen_v6_1.h"
#include "noise.h"
#include "settings.h"

class TestFmNoise : public TestBase
{
public:
	TestFmNoise() { TestManager::registerTestModule(this); }
	const char *getName() override { return "TestFmNoise"; }
	void runTests(IGameDef *) override
	{
		TEST(testProfile);
		TEST(testV7Profiles);
		TEST(testStart);
		TEST(testStartBulk);
		TEST(testSettings);
		TEST(testV6_1LegacyProfileRoundTrip);
		TEST(testGrowth);
		TEST(testLegacyScaling);
		TEST(testBulkReset);
		TEST(testBulk3D);
		TEST(testLargeCoordinatePhase);
		TEST(testOffsetSpread);
	}

	void testV7Profiles()
	{
		std::unique_ptr<MapgenParams> plain(Mapgen::createMapgenParams(MAPGEN_V7));
		auto &v7 = static_cast<MapgenV7Params &>(*plain);
		const auto &mountains = v7.np_mount_height.far_scale;
		UASSERT(mountains.start == 0);
		UASSERT(farscale(mountains, 0, 0) == 1);
		UASSERT(std::abs(farscale(mountains, 38000, 0) - 1.65) < 0.00001);
		UASSERT(std::abs(farscale(v7.np_terrain_base.far_scale, 26000, 0) - 1.35) <
				0.00001);

		Settings settings;
		v7.writeParams(&settings);
		v7.MapgenParams::writeParams(&settings);
		settings.getGroup("mgv7_np_mount_height")->set("far_scale_start", "42000");
		v7.MapgenParams::readParams(&settings);
		v7.readParams(&settings);
		UASSERT(mountains.start == 42000);
		UASSERT(mountains.period == 52000);
		UASSERT(v7.np_mount_height.far_spread.period == 110000);
		UASSERT(v7.np_mount_height.far_persist.period == 67000);
		UASSERT(v7.np_mount_height.far_lacunarity.period == 89000);
		MapgenV6_1Params v6_1;
		v6_1.writeParams(&settings);
		settings.getGroup("mg_dungeon_room_count")->set("far_scale", "1.5");
		v6_1.readParams(&settings);
		const auto &rooms = v6_1.np_dungeon_room_count.far_scale;
		UASSERT(fmDungeonRoomLimit(rooms, {30000, 30000, 28000}) == 24);
		const auto &size = v6_1.np_dungeon_start_room_size.far_scale;
		UASSERT(std::abs(fmDungeonLayoutScale(size, {28000, 0, 29000}) - 1.35) < 0.00001);

		std::unique_ptr<MapgenParams> earth(Mapgen::createMapgenParams(MAPGEN_EARTH));
		UASSERT(!static_cast<MapgenV7Params &>(*earth).np_mount_height.farConfigured());
	}

	void testProfile()
	{
		UASSERT(farscale(FarScaleParams{2, 100, 20, 1, 0, 0}, 40.0) == 1.5);
		UASSERT(farscale(FarScaleParams{2, 100, 20, 1, 0, 0}, double(0), 0.0) == 1);
		UASSERT(farscale(FarScaleParams{2, 100, 20, 1, 0, 0}, double(40), 0.0) == 1.5);
		UASSERT(farscale(FarScaleParams{2, 100, 20, 1, 0, 0}, double(80), 0.0) == 2);
		UASSERT(farscale(FarScaleParams{2, 100, 20, 1, 0, 0}, double(90), 0.0) == 1.5);
		UASSERT(farscale(FarScaleParams{2, 100, 20, 1, 0, 0}, double(100), 0.0) == 1);
		UASSERT(farscale(FarScaleParams{2, 100, 0, 1, 0, 0}, double(50), 0.0) == 1.5);
		UASSERT(farscale(FarScaleParams{2, 100, 0, 1, 0, 0}, double(100), 0.0) == 1);
		UASSERT(farscale(FarScaleParams{2, 100, 0, 1, 0, 0}, double(2147483601.0), 0.0) ==
				1.01);
	}

	void testStart()
	{
		FarScaleParams default_params;
		default_params.value = 2;
		UASSERT(farscale(default_params, 0.0, 0.0) == 1);
		UASSERT(farscale(default_params, 30000.0, 0.0) > 1);
		UASSERT(farscale(default_params, 31001.0, 0.0) > 1);
		FarScaleParams params{2, 100, 20, 1.5, 5, 31000};
		UASSERT(farscale(params, 0.0, 0.0) == 1);
		UASSERT(farscale(params, 30999.0, 0.0) == 1);
		UASSERT(farscale(params, 31000.0, 0.0) == 1);
		UASSERT(farscale(params, 31040.0, 0.0) == 1.5);
		UASSERT(farscale(params, -31080.0, 0.0) == 2);
		UASSERT(farscale(params, 31100.0, 0.0) == 1);
		UASSERT(farscale(params, 31180.0, 0.0) == 3);
		UASSERT(farscale(params, 15500.0, 15540.0) == 1.5);
		UASSERT(farscale(params, 10000.0, 10000.0, 11040.0) == 1.5);
	}

	void testStartBulk()
	{
		NoiseParams np(0, 1, v3f(50, 50, 50), 9, 1, 0.6, 2);
		np.far_scale = 2;
		np.far_scale.period = 100;
		Noise combined(&np, 1337, 5, 1);
		Noise separate(&np, 1337, 1, 1);
		float *values = combined.noiseMap2D(30998, 0);
		for (unsigned i = 0; i < 5; ++i) {
			float *single = separate.noiseMap2D(30998 + i, 0);
			UASSERT(std::fabs(values[i] - single[0]) < 0.0001);
			UASSERT(std::fabs(values[i] - NoiseFractal2D(&np, 30998 + i, 0, 1337)) <
					0.0001);
		}
	}

	void testGrowth()
	{
		FarScaleParams params{2, 100, 20, 1.5, 5, 0};
		UASSERT(farscale(params, 80.0, 0.0) == 2);
		UASSERT(farscale(params, 180.0, 0.0) == 3);
		UASSERT(farscale(params, 280.0, 0.0) == 4.5);
		UASSERT(farscale(params, 380.0, 0.0) == 5);
		UASSERT(farscale(params, 100.0, 0.0) == 1);
		UASSERT(farscale(params, 190.0, 0.0) == 2);
		UASSERT(farscale(params, 2147483600.0, 0.0) == 1);
		UASSERT(farscale(params, 2147483680.0, 0.0) == 5);
		params.value = 0;
		params.maximum = 0;
		UASSERT(std::isfinite(farscale(params, 2147483680.0, 0.0)));
	}

	void testSettings()
	{
		Settings settings;
		NoiseParams input;
		input.far_scale = 2;
		input.far_spread = 3;
		input.far_persist = 4;
		input.far_lacunarity = 5;
		input.far_scale.start = 31001;
		input.far_spread.start = 32000;
		input.far_persist.start = 33000;
		input.far_lacunarity.start = 34000;
		input.far_scale.period = 2147483601.0;
		input.far_spread.reset = 5000;
		input.far_spread.period = 70000;
		input.far_persist.period = 80000;
		input.far_persist.reset = 2000;
		input.far_lacunarity.period = 90000;
		input.far_lacunarity.reset = 3000;
		input.far_scale.growth = 1.0000001;
		input.far_scale.maximum = 5;
		input.far_spread.growth = 1.25;
		input.far_spread.maximum = 3;
		UASSERT(settings.setNoiseParams("noise", input));
		SettingsPtr group = settings.getGroup("noise");
		UASSERT(group->exists("far_scale"));
		UASSERT(group->exists("far_scale_start"));
		UASSERT(group->exists("far_spread_start"));
		UASSERT(group->exists("far_persist_start"));
		UASSERT(group->exists("far_lacunarity_start"));
		UASSERT(group->exists("far_scale_period"));
		UASSERT(group->exists("far_scale_growth"));
		UASSERT(group->exists("far_scale_maximum"));
		UASSERT(group->exists("far_spread"));
		UASSERT(group->exists("far_spread_period"));
		UASSERT(group->exists("far_spread_reset"));
		UASSERT(group->exists("far_spread_growth"));
		UASSERT(group->exists("far_spread_maximum"));
		UASSERT(group->exists("far_persist"));
		UASSERT(group->exists("far_persist_period"));
		UASSERT(group->exists("far_persist_reset"));
		UASSERT(group->exists("far_lacunarity"));
		UASSERT(group->exists("far_lacunarity_period"));
		UASSERT(group->exists("far_lacunarity_reset"));
		NoiseParams output;
		UASSERT(settings.getNoiseParams("noise", output));
		UASSERT(output.far_scale.value == input.far_scale.value);
		UASSERT(output.far_spread.value == input.far_spread.value);
		UASSERT(output.far_persist.value == input.far_persist.value);
		UASSERT(output.far_lacunarity.value == input.far_lacunarity.value);
		UASSERT(output.far_scale.start == input.far_scale.start);
		UASSERT(output.far_spread.start == input.far_spread.start);
		UASSERT(output.far_persist.start == input.far_persist.start);
		UASSERT(output.far_lacunarity.start == input.far_lacunarity.start);
		UASSERT(output.far_scale.period == input.far_scale.period);
		UASSERT(output.far_scale.growth == input.far_scale.growth);
		UASSERT(output.far_scale.maximum == input.far_scale.maximum);
		UASSERT(output.far_spread.growth == input.far_spread.growth);
		UASSERT(output.far_spread.maximum == input.far_spread.maximum);
		UASSERT(output.far_spread.reset == input.far_spread.reset);
		UASSERT(output.far_spread.period == input.far_spread.period);
		UASSERT(output.far_persist.period == input.far_persist.period);
		UASSERT(output.far_persist.reset == input.far_persist.reset);
		UASSERT(output.far_lacunarity.period == input.far_lacunarity.period);
		UASSERT(output.far_lacunarity.reset == input.far_lacunarity.reset);

		input.far_scale.start = 0;
		UASSERT(settings.setNoiseParams("noise", input));
		output.far_scale.start = 31000;
		UASSERT(settings.getNoiseParams("noise", output));
		UASSERT(output.far_scale.start == 0);
	}

	void testV6_1LegacyProfileRoundTrip()
	{
		const char *terrain_name = "mgv6_1_np_terrain_higher";
		MapgenV6_1Params server;
		auto &terrain = server.np_terrain_higher;
		terrain.far_scale = FarScaleParams{.value = 50};
		terrain.far_spread = FarScaleParams{};
		terrain.far_persist = FarScaleParams{.value = 0.3f};
		terrain.far_lacunarity = FarScaleParams{};
		Settings settings;
		server.writeParams(&settings);

		MapgenV6_1Params restored;
		restored.readParams(&settings);
		UASSERT(!restored.np_terrain_higher.farConfigured());
		UASSERT(restored.np_terrain_higher.far_scale.value == 50);

		Settings old_packet;
		old_packet.setGroup(terrain_name, *settings.getGroup(terrain_name));
		auto group = old_packet.getGroup(terrain_name);
		for (const char *name :
				{"far_scale", "far_spread", "far_persist", "far_lacunarity"}) {
			const std::string prefix = std::string(name) + "_";
			for (const char *field : {"start", "period", "reset", "growth", "maximum"})
				group->remove(prefix + field);
		}
		fmCompleteReceivedFarProfiles(old_packet);

		MapgenV6_1Params client;
		client.readParams(&old_packet);
		auto &received = client.np_terrain_higher;
		UASSERT(!received.farConfigured());
		UASSERT(NoiseFractal2D_PO(&received, 2400, 0.5f, -3600, 0.5f, 1234) ==
				NoiseFractal2D_PO(&terrain, 2400, 0.5f, -3600, 0.5f, 1234));
	}

	void testLegacyScaling()
	{
		NoiseParams base(0, 1, v3f(50, 50, 50), 9, 3, 0.6, 2);
		NoiseParams scaled = base;
		scaled.offset = 3;
		scaled.scale = 4;
		scaled.far_scale = 2;
		scaled.far_scale.start = 0;
		const float factor = farscale(opos_t(2), 100.0f, 20.0f);
		const float expected = 3 + NoiseFractal2D(&base, 100, 20, 1337) * 4 * factor;
		UASSERT(std::fabs(NoiseFractal2D(&scaled, 100, 20, 1337) - expected) < 0.00001);
		Noise base_map(&base, 1337, 4, 1);
		Noise scaled_map(&scaled, 1337, 4, 1);
		float *base_values = base_map.noiseMap2D(100, 20);
		float *scaled_values = scaled_map.noiseMap2D(100, 20);
		for (unsigned i = 0; i < 4; ++i)
			UASSERT(std::fabs(scaled_values[i] - (3 + base_values[i] * 4 * factor)) <
					0.00001);
	}

	void testBulkReset()
	{
		NoiseParams np(0, 1, v3f(50, 50, 50), 9, 1, 0.6, 2);
		np.far_scale.start = 0;
		np.far_spread.start = 0;
		np.far_persist.start = 0;
		np.far_lacunarity.start = 0;
		np.far_scale.period = 100;
		np.far_spread.period = 100;
		np.far_persist.period = 100;
		np.far_lacunarity.period = 100;
		np.far_scale.reset = 20;
		np.far_spread.reset = 20;
		np.far_persist.reset = 20;
		np.far_lacunarity.reset = 20;
		np.far_scale = 2;
		Noise noise(&np, 1337, 5, 1);
		float *values = noise.noiseMap2D(98, 0);
		for (unsigned i = 0; i < 5; ++i)
			UASSERT(std::fabs(values[i] - NoiseFractal2D(&np, 98 + i, 0, 1337)) < 0.0001);
	}
	void testBulk3D()
	{
		NoiseParams np(0, 1, v3f(50, 50, 50), 9, 1, 0.6, 2);
		np.far_scale.start = 0;
		np.far_spread.start = 0;
		np.far_persist.start = 0;
		np.far_lacunarity.start = 0;
		np.far_scale.period = 100;
		np.far_spread.period = 100;
		np.far_persist.period = 100;
		np.far_lacunarity.period = 100;
		np.far_scale.reset = 20;
		np.far_spread.reset = 20;
		np.far_persist.reset = 20;
		np.far_lacunarity.reset = 20;
		np.far_scale = 2;
		Noise noise(&np, 1337, 3, 2, 2);
		float *values = noise.noiseMap3D(97, 0, 0);
		for (unsigned z = 0; z < 2; ++z)
			for (unsigned y = 0; y < 2; ++y)
				for (unsigned x = 0; x < 3; ++x)
					UASSERT(std::fabs(values[x + 3 * (y + 2 * z)] -
									  NoiseFractal3D(&np, 97 + x, y, z, 1337)) < 0.0001);
	}

	void testLargeCoordinatePhase()
	{
		NoiseParams np(0, 1, v3f(1000000, 1000000, 1000000), 9, 1, 0.6, 2);
		np.far_scale.start = 0;
		np.far_spread.start = 0;
		np.far_persist.start = 0;
		np.far_lacunarity.start = 0;
		np.far_scale.period = 100;
		np.far_spread.period = 100;
		np.far_persist.period = 100;
		np.far_lacunarity.period = 100;
		np.far_scale = 2;
		Noise scaled(&np, 1337, 3, 1);
		np.far_scale = 1;
		Noise base(&np, 1337, 3, 1);
		const float origin = 2147483520.0f;
		float *scaled_values = scaled.noiseMap2D(origin, 0);
		float *base_values = base.noiseMap2D(origin, 0);
		for (unsigned i = 0; i < 3; ++i)
			UASSERT(std::fabs(scaled_values[i] - base_values[i] * (1.20 + i * 0.01)) <
					0.00001);
	}
	void testOffsetSpread()
	{
		NoiseParams np(0, 1, v3f(50, 70, 90), 9, 3, 0.6, 2);
		np.far_scale.start = 0;
		np.far_spread.start = 0;
		np.far_persist.start = 0;
		np.far_lacunarity.start = 0;
		np.far_scale.period = 100;
		np.far_spread.period = 120;
		np.far_persist.period = 140;
		np.far_lacunarity.period = 160;
		np.far_scale.reset = 20;
		np.far_spread.reset = 15;
		np.far_persist.reset = 10;
		np.far_lacunarity.reset = 5;
		np.far_spread = 1;
		np.far_spread.growth = 1.2;
		np.far_spread.maximum = 3;
		np.far_persist = 1.2;
		np.far_lacunarity = 1.1;
		np.far_scale = 2;
		Noise whole2d(&np, 1337, 4, 1);
		Noise split2d(&np, 1337, 1, 1);
		float *whole = whole2d.noiseMap2D_PO(98, 0.75f, 0, -0.5f);
		for (unsigned i = 0; i < 4; ++i) {
			float *single = split2d.noiseMap2D_PO(98 + i, 0.75f, 0, -0.5f);
			UASSERT(std::fabs(whole[i] - single[0]) < 0.00001);
		}

		Noise whole3d(&np, 1337, 3, 2, 2);
		Noise split3d(&np, 1337, 1, 1, 1);
		whole = whole3d.noiseMap3D_PO(97, 0.75f, 0, -0.5f, 0, 0.25f);
		for (unsigned z = 0; z < 2; ++z)
			for (unsigned y = 0; y < 2; ++y)
				for (unsigned x = 0; x < 3; ++x) {
					float *single =
							split3d.noiseMap3D_PO(97 + x, 0.75f, y, -0.5f, z, 0.25f);
					UASSERT(std::fabs(whole[x + 3 * (y + 2 * z)] - single[0]) < 0.00001);
				}
	}
};

static TestFmNoise g_test_instance;
