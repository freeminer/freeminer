#include "test.h"

#include "mapgen/earth/arnis-cpp/src/element_processing/building_eras.h"

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace
{
arnis::tags_t make_tags(
		std::initializer_list<std::pair<const char *, const char *>> pairs)
{
	arnis::tags_t tags;
	for (const auto &[key, value] : pairs)
		tags.emplace(key, value);
	return tags;
}

arnis::ProcessedElement dated_building(std::uint64_t id, int x, int z, const char *year,
		std::initializer_list<std::pair<const char *, const char *>> extra = {})
{
	arnis::ProcessedWay way;
	way.id = id;
	way.tags = make_tags({{"building", "yes"}, {"start_date", year}});
	for (const auto &[key, value] : extra)
		way.tags.insert_or_assign(key, value);
	const auto node = [id](std::uint64_t i, int px, int pz) {
		arnis::ProcessedNode result{};
		result.id = id * 10 + i;
		result.x = px;
		result.z = pz;
		return result;
	};
	way.nodes = {node(0, x, z), node(1, x + 6, z), node(2, x + 6, z + 6),
			node(3, x, z + 6), node(0, x, z)};
	return arnis::ProcessedElement(std::move(way));
}
} // namespace

class TestFmArnisBuildingEras : public TestBase
{
public:
	TestFmArnisBuildingEras() { TestManager::registerTestModule(this); }
	const char *getName() override { return "TestFmArnisBuildingEras"; }
	void runTests(IGameDef *) override
	{
		TEST(testClearPreWarMajorityInfersTraditionalEra);
		TEST(testPostWarMajorityDoesNotInferEra);
		TEST(testListedBuildingsDoNotVote);
		TEST(testOnlyModestNonInstitutionalBuildingsInherit);
		TEST(testStalinistClassicalStylesAreOrnate);
	}

	void testClearPreWarMajorityInfersTraditionalEra()
	{
		std::vector<arnis::ProcessedElement> elements;
		for (int i = 0; i < 6; ++i)
			elements.push_back(dated_building(i + 1, i * 15, 0, "1890"));
		elements.push_back(dated_building(20, 40, 30, "1965"));
		const auto index = arnis::building_eras::EraIndex::build(elements, 1.0);
		const auto inferred = index.infer(40, 10);
		UASSERT(inferred.has_value());
		UASSERT(inferred->first == arnis::osm_parser::ArchEra::TraditionalPreWar);
		UASSERT(inferred->second == 1890);
	}

	void testPostWarMajorityDoesNotInferEra()
	{
		std::vector<arnis::ProcessedElement> elements;
		for (int i = 0; i < 7; ++i)
			elements.push_back(dated_building(i + 1, i * 15, 0, "1965"));
		const auto index = arnis::building_eras::EraIndex::build(elements, 1.0);
		UASSERT(!index.infer(40, 10).has_value());
	}

	void testListedBuildingsDoNotVote()
	{
		std::vector<arnis::ProcessedElement> elements;
		for (int i = 0; i < 6; ++i)
			elements.push_back(
					dated_building(i + 1, i * 15, 0, "1890", {{"heritage", "4"}}));
		const auto index = arnis::building_eras::EraIndex::build(elements, 1.0);
		UASSERT(!index.infer(40, 10).has_value());
	}

	void testOnlyModestNonInstitutionalBuildingsInherit()
	{
		UASSERT(arnis::building_eras::takes_neighbours_era(
				make_tags({{"building", "apartments"}}), 400.0));
		UASSERT(!arnis::building_eras::takes_neighbours_era(
				make_tags({{"building", "apartments"}, {"building:levels", "9"}}),
				400.0));
		UASSERT(!arnis::building_eras::takes_neighbours_era(
				make_tags({{"building", "yes"}, {"amenity", "townhall"}}), 400.0));
		UASSERT(!arnis::building_eras::takes_neighbours_era(
				make_tags({{"building", "school"}}), 400.0));
	}

	void testStalinistClassicalStylesAreOrnate()
	{
		for (const char *style : {"stalinist_neoclassicism", "stalinist",
					 "stalinist_empire", "socialist_classicism", "socialist_realism"}) {
			auto tags =
					make_tags({{"building:architecture", style}, {"start_date", "1952"}});
			UASSERT(arnis::osm_parser::building_arch_era_dated(tags, 1952) ==
					arnis::osm_parser::ArchEra::HistoricOrnate);
			UASSERT(arnis::osm_parser::building_style_hint(tags) ==
					arnis::osm_parser::StyleHint::Masonry);
		}
		auto brutalist = make_tags({{"building:architecture", "brutalist"}});
		UASSERT(arnis::osm_parser::building_arch_era_dated(brutalist, std::nullopt) ==
				arnis::osm_parser::ArchEra::PostWarPanel);
	}
};

static TestFmArnisBuildingEras g_test_fm_arnis_building_eras;
