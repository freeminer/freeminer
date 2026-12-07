// SPDX-License-Identifier: GPL-3.0-or-later
#include "test.h"
#include "mapgen/mapgen_indev.h"
#include "settings.h"

class TestFmIndev : public TestBase
{
public:
	TestFmIndev() { TestManager::registerTestModule(this); }
	const char *getName() override { return "TestFmIndev"; }
	void runTests(IGameDef *) override
	{
		TEST(testFlags);
		TEST(testLegacyFlags);
		TEST(testRoundTrip);
	}
	void testFlags()
	{
		Settings settings;
		settings.set("mgv6_spflags", "nofloatlands,trees");
		settings.set("mgindev_spflags", "floatlands,notrees");
		MapgenIndevParams params;
		params.readParams(&settings);
		UASSERT(params.spflags & MGV6_FLOATLANDS);
		UASSERT(!(params.spflags & MGV6_TREES));

		settings.set("mgv6_spflags", "floatlands");
		settings.set("mgindev_spflags", "nofloatlands");
		params.readParams(&settings);
		UASSERT(!(params.spflags & MGV6_FLOATLANDS));
	}
	void testLegacyFlags()
	{
		Settings settings;
		settings.set("mgv6_spflags", "floatlands,trees");
		MapgenIndevParams params;
		params.readParams(&settings);
		UASSERT(params.spflags & MGV6_FLOATLANDS);
		UASSERT(params.spflags & MGV6_TREES);
	}
	void testRoundTrip()
	{
		Settings settings;
		MapgenIndevParams original;
		original.spflags = MGV6_FLOATLANDS | MGV6_SNOWBIOMES;
		original.writeParams(&settings);
		UASSERT(settings.exists("mgindev_spflags"));
		MapgenIndevParams restored;
		restored.readParams(&settings);
		UASSERT(restored.spflags == original.spflags);

		const auto &mountains = restored.np_terrain_higher.far_scale;
		UASSERT(mountains.start == 31000);
		UASSERT(farscale(mountains, 31000, 0) == 1);
		UASSERT(std::abs(farscale(mountains, 66000, 0) - 2.8) < 0.00001);
		UASSERT(std::abs(farscale(mountains, 113000, 0) - 2.8 * 1.22) < 0.00001);
		const auto &persistence = restored.np_terrain_higher.far_persist;
		UASSERT(std::abs(persistence.value - 1.10) < 0.00001);
		UASSERT(persistence.start == 31000);
		UASSERT(persistence.period == 67000);
		UASSERT(persistence.reset == 23000);

		settings.getGroup("mgindev_np_terrain_higher")->set("far_scale_start", "0");
		restored.readParams(&settings);
		UASSERT(restored.np_terrain_higher.far_scale.start == 0);
		UASSERT(restored.np_terrain_higher.far_scale.period == 47000);
	}
};
static TestFmIndev g_test_instance;
