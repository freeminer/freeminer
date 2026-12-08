/*
Copyright (C) 2024 proller <proler@gmail.com>
*/

/*
This file is part of Freeminer.

Freeminer is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Freeminer  is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Freeminer.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <filesystem>

#include "constants.h"
#include "fm_weather_simulation.h"
#include "fm_weather_altitude.h"
#include "fm_earth_climate.h"
#include "emerge.h"
#include "mapgen/earth/png_holder.h"
#include "mapgen/mg_decoration.h"
#include "mapgen/mg_ore.h"
#include "server.h"
#include "irr_v2d.h"
#include "irr_v3d.h"
#include "irrlichttypes.h"
#include "log_types.h"
#include "map.h"
#include "mapblock.h"
#include "mapgen_earth.h"
#include "earth/fm_arnis_rail_notify.h"
#include "mapgen/earth/hgt.h"
#include "mapgen/earth/http.h"
#include "mapnode.h"
#include "mg_biome.h"
#include "nodedef.h"
#include "serverenvironment.h"
#include "servermap.h"
#include "settings.h"
#include "voxel.h"
#include "voxelalgorithms.h"
#if USE_OSMIUM
#include "mapgen/earth/rgb_temp.h"
#include "earth/osmium-inl.h"
#include <osmium/area/assembler.hpp>
#include <osmium/area/multipolygon_manager.hpp>
#include <osmium/dynamic_handler.hpp>
#include <osmium/geom/tile.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/sparse_mem_array.hpp>
#include <osmium/io/file.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/osm/entity_bits.hpp>
#include <osmium/osm/node.hpp>
#include <osmium/osm/way.hpp>
#include <osmium/tags/tags_filter.hpp>
#if USE_OSMIUM_TOOL
#include "mapgen/earth/osmium-tool/src/command_extract.hpp"
#endif
#endif

#undef stoi

std::unique_ptr<maps_holder_t> MapgenEarth::maps_holder;

namespace
{
// The source rasters store signed 16-bit elevations. Keep a finite envelope for
// empty/solid rejection and the legacy vertical ground query.
constexpr double earth_min_elevation = -32768;
constexpr double earth_max_elevation = 32767;

// Earth floatlands start 5 km above both zero and the local surface. Preserve
// the configured v7 band thickness, moving its lower edge to Earth's cutoff.
std::pair<double, double> earth_floatland_bounds(
		pos_t surface, double vertical_scale, const MapgenV7Params &params)
{
	const double bottom =
			std::max(0.0, double(surface)) + 5000.0 / std::abs(vertical_scale);
	return {bottom, bottom + std::max(1.0, double(params.floatland_ymax) -
												   params.floatland_ymin)};
}

v3opos_t earth_node_position(const v3pos_t &p)
{
	return {static_cast<opos_t>(p.X), static_cast<opos_t>(p.Y), static_cast<opos_t>(p.Z)};
}

pos_t earth_altitude_node(double altitude)
{
	return static_cast<pos_t>(
			std::clamp(std::ceil(altitude), double(std::numeric_limits<pos_t>::lowest()),
					double(std::numeric_limits<pos_t>::max())));
}
}

template <class Projection>
void MapgenEarth::bindProjection(const fm_earth::Parameters &params)
{
	projection.bind<Projection>(params);
	if constexpr (!std::is_same_v<Projection, fm_earth::Flat>)
		projected_terrain = &MapgenEarth::generateProjectedTerrain<Projection>;
	else
		projected_terrain = nullptr;
}

void MapgenEarth::configureProjection(const Json::Value &params)
{
	fm_earth::Parameters p;
	p.scale = scale;
	p.center = center;
	const auto &config = params["projection"];
	if (!config.isNull() && !config.isObject() && !config.isString())
		throw std::invalid_argument("mg_earth.projection must be a name or object");
	const std::string type =
			config.isString() ? config.asString() : config.get("type", "flat").asString();
	if (config.isObject()) {
		p.radius = config.get("radius", p.radius).asDouble();
		p.major_radius = config.get("major_radius", p.major_radius).asDouble();
		if (const auto &origin = config["origin"]; origin.isObject())
			p.origin = {static_cast<opos_t>(origin.get("x", 0).asDouble()),
					static_cast<opos_t>(origin.get("y", 0).asDouble()),
					static_cast<opos_t>(origin.get("z", 0).asDouble())};
	}
	for (double value : {scale.X, scale.Y, scale.Z})
		if (!std::isfinite(value) || value == 0 || (type != "flat" && value < 0))
			throw std::invalid_argument(
					"mg_earth.scale components must be finite, nonzero, and positive for curved worlds");
	for (double value : {center.X, center.Y, center.Z, double(p.origin.X),
				 double(p.origin.Y), double(p.origin.Z)})
		if (!std::isfinite(value))
			throw std::invalid_argument(
					"mg_earth center and projection origin must be finite");
	if (!std::isfinite(p.radius) || p.radius <= 0 || !std::isfinite(p.major_radius) ||
			p.major_radius <= 0)
		throw std::invalid_argument(
				"mg_earth projection radii must be finite and positive");
	if (type != "flat") {
		const double limit = MAX_MAP_GENERATION_LIMIT;
		const double extent = p.radius + (type == "torus" ? p.major_radius : 0);
		const double relief =
				std::max(std::abs(std::ceil(earth_min_elevation / scale.Y) - center.Y),
						std::abs(std::ceil(earth_max_elevation / scale.Y) - center.Y));
		if (!std::isfinite(relief) || relief >= limit || extent >= limit ||
				std::abs(p.origin.X) + extent >= limit ||
				std::abs(p.origin.Y) + p.radius >= limit ||
				std::abs(p.origin.Z) + extent >= limit)
			throw std::invalid_argument(
					"mg_earth projection exceeds the coordinate range");
	}
	if (type == "flat")
		bindProjection<fm_earth::Flat>(p);
	else if (type == "sphere" || type == "spherical")
		bindProjection<fm_earth::Sphere>(p);
	else if (type == "inverted_sphere" || type == "inside_sphere")
		bindProjection<fm_earth::InvertedSphere>(p);
	else if (type == "cube")
		bindProjection<fm_earth::Cube>(p);
	else if (type == "torus") {
		if (p.major_radius <= p.radius)
			throw std::invalid_argument("mg_earth torus major_radius must exceed radius");
		bindProjection<fm_earth::Torus>(p);
	} else {
		throw std::invalid_argument("Unknown mg_earth projection: " + type);
	}
	if (projection.curved)
		infostream
				<< "Earth projection: " << type
				<< "; OSM buildings and directional liquid flow await curved placement/gravity\n";
}

fm_earth::Sample MapgenEarth::sampleEarth(const v3pos_t &p) const
{
	return projection.sample(earth_node_position(p));
}

double MapgenEarth::projectedElevation(const fm_earth::Sample &sample, block_step_t step)
{
	// HGT takes floats: avoid rounding the north pole to the nonexistent N90
	// tile. Longitude 180 always belongs to the -180 seam tile.
	const float lat = std::clamp(
			static_cast<float>(sample.lat), -90.0f, std::nextafter(90.0f, 0.0f));
	float lon = static_cast<float>(fm_earth::wrap(sample.lon));
	if (lon >= 180.0f)
		lon = -180.0f;
	const double height =
			maps_holder->hgt_reader.get(lat, lon, step, mg_params->world_elevation_step);
	return std::ceil(std::clamp(std::isfinite(height) ? height : 0.0, earth_min_elevation,
							 earth_max_elevation) /
					 scale.Y) -
		   center.Y;
}

v3pos_t MapgenEarth::climatePosition(const v3pos_t &p) const
{
	if (!projection.curved)
		return p;
	return {p.X, earth_altitude_node(projection.altitude(earth_node_position(p))), p.Z};
}

bool MapgenEarth::visible_water_level(const v3pos_t &p)
{
	if (projection.curved)
		return projection.altitude(earth_node_position(p)) <= water_level;
	return MapgenV7::visible_water_level(p);
}

pos_t MapgenEarth::projectedGroundLevel(const v2pos_t &p, block_step_t step)
{
	// Compatibility for callers that still ask for a single Y: find the uppermost
	// solid voxel in this vertical ray. Holes/outside columns have no ground.
	const auto ceiling =
			projection.top(p.X, p.Y, std::ceil(earth_max_elevation / scale.Y) - center.Y);
	if (!ceiling)
		return MAX_MAP_GENERATION_LIMIT;
	const double bottom = 2 * projection.parameters.origin.Y - *ceiling;
	const pos_t top =
			earth_altitude_node(std::min(*ceiling, double(MAX_MAP_GENERATION_LIMIT - 1)));
	const pos_t end =
			earth_altitude_node(std::max(bottom, double(-MAX_MAP_GENERATION_LIMIT + 1)));
	for (pos_t y = top; y >= end; --y) {
		const auto sample = sampleEarth({p.X, y, p.Y});
		if (sample.altitude <= projectedElevation(sample, step))
			return y;
	}
	return MAX_MAP_GENERATION_LIMIT;
}

template <class Projection>
int MapgenEarth::generateProjectedTerrain()
{
	const Projection geometry{projection.parameters};
	const auto extent = vm->m_area.getExtent();
	const double low = std::ceil(earth_min_elevation / scale.Y) - center.Y;
	const double high = std::ceil(earth_max_elevation / scale.Y) - center.Y;

	// Layer ranges refer to altitude, not world Y. Distance-to-surface functions
	// are 1-Lipschitz, so this encloses every altitude in the chunk.
	const auto start = earth_node_position(node_min), end = earth_node_position(node_max);
	const double a = geometry.altitude(start);
	const double diagonal = (end - start).getLength();
	layers_node.clear();
	for (const auto &layer : layers) {
		if (layer.height_max < a - diagonal || layer.height_min > a + diagonal)
			continue;
		for (int i = 0; i < layer.thickness; ++i)
			layers_node.emplace_back(layer.node);
	}
	if (layers_node.empty())
		layers_node.emplace_back(n_stone);
	layers_node_size = layers_node.size();

	for (pos_t z = node_min.Z; z <= node_max.Z; ++z) {
		for (pos_t x = node_min.X; x <= node_max.X; ++x) {
			u32 index = vm->m_area.index(x, node_min.Y, z);
			for (pos_t y = node_min.Y; y <= node_max.Y; ++y) {
				const v3pos_t pos{x, y, z};
				const auto world = earth_node_position(pos);
				const double altitude = geometry.altitude(world);
				if (altitude > std::max(high, double(water_level))) {
					vm->m_data[index] = n_air;
				} else if (altitude < low) {
					if (!vm->m_data[index])
						vm->m_data[index] = n_stone;
				} else {
					// Concrete projection: no type checks, virtual calls or projection
					// function-pointer dispatch inside this voxel loop.
					const auto sample = geometry.sample(world);
					const double height = projectedElevation(sample, 0);
					if (altitude <= height) {
						if (!vm->m_data[index])
							vm->m_data[index] =
									earth_layer_get(x, earth_altitude_node(altitude), z,
											earth_altitude_node(height), 0);
					} else {
						vm->m_data[index] = altitude <= water_level ? n_water : n_air;
					}
				}
				vm->m_area.add_y(extent, index, 1);
			}
		}
	}
	return 0;
}

namespace
{
constexpr float EARTH_TAVG_MIN_C = -60.0f;
constexpr float EARTH_TAVG_MAX_C = 60.0f;
constexpr float EARTH_VAPR_MAX_KPA = 5.0f;
constexpr float EARTH_WIND_MAX_MS = 20.0f;

int earth_wrap_image_x(double lon, int width)
{
	double x01 = std::fmod(lon + 180.0, 360.0);
	if (x01 < 0.0)
		x01 += 360.0;
	const int x = static_cast<int>(x01 / 360.0 * width);
	return std::clamp(x, 0, width - 1);
}

int earth_clamp_image_y(double lat, int height)
{
	const int y = static_cast<int>((90.0 - lat) / 180.0 * height);
	return std::clamp(y, 0, height - 1);
}

std::optional<RGBA> earth_sample_image(const PngImage &image, const ll &pos)
{
	if (image.width() <= 0 || image.height() <= 0)
		return {};

	return image.get_pixel(earth_wrap_image_x(pos.lon, image.width()),
			earth_clamp_image_y(pos.lat, image.height()));
}

float earth_pixel_gray01(const RGBA &pixel)
{
	return (static_cast<float>(pixel.getRed()) + static_cast<float>(pixel.getGreen()) +
				   static_cast<float>(pixel.getBlue())) /
		   (3.0f * 255.0f);
}

float earth_smoothstep(float edge0, float edge1, float x)
{
	const float range = edge1 - edge0;
	if (std::abs(range) < 0.0001f)
		return x >= edge1 ? 1.0f : 0.0f;

	float t = (x - edge0) / range;
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

float earth_pixel_to_tavg_celsius(const RGBA &pixel)
{
	const float gray = std::clamp(earth_pixel_gray01(pixel), 0.0f, 1.0f);
	return EARTH_TAVG_MIN_C + gray * (EARTH_TAVG_MAX_C - EARTH_TAVG_MIN_C);
}

float earth_pixel_to_vapr_kpa(const RGBA &pixel)
{
	const float gray = earth_pixel_gray01(pixel);
	return std::clamp(gray * EARTH_VAPR_MAX_KPA, 0.0f, EARTH_VAPR_MAX_KPA);
}

float earth_pixel_to_cloud_percent(const RGBA &pixel)
{
	return std::clamp(earth_pixel_gray01(pixel) * 100.0f, 0.0f, 100.0f);
}

float earth_pixel_to_wind_ms(const RGBA &pixel)
{
	const float gray = std::clamp(earth_pixel_gray01(pixel), 0.0f, 1.0f);
	return (gray * 2.0f - 1.0f) * EARTH_WIND_MAX_MS;
}

float earth_apply_heat_adjustments(float heat, const v3pos_t &p,
		const BiomeManager *biomemgr, float timeofday, bool use_weather)
{
	if (!biomemgr)
		return heat;

	if (use_weather) {
		heat += biomemgr->weather_heat_daily *
				(sin(cycle_shift(timeofday, -0.25) * M_PI) - 0.5f);
	}
	heat += weather::altitude_heat(static_cast<double>(p.Y),
			biomemgr->weather_heat_height, biomemgr->weather_hot_core,
			biomemgr->weather_heat_deep_min, biomemgr->weather_hot_core_heat,
			WEATHER_LIMIT);
	return heat;
}

std::string earth_vapr_month_filename(size_t month)
{
	char name[32];
	std::snprintf(name, sizeof(name), "earth_vapr_%02zu.png", month + 1);
	return name;
}

std::string earth_tavg_month_filename(size_t month)
{
	char name[32];
	std::snprintf(name, sizeof(name), "earth_tavg_%02zu.png", month + 1);
	return name;
}

std::string earth_cloud_month_filename(size_t month)
{
	char name[32];
	std::snprintf(name, sizeof(name), "earth_cloud_%02zu.png", month + 1);
	return name;
}

std::string earth_wind_month_filename(char component, size_t month)
{
	char name[32];
	std::snprintf(name, sizeof(name), "earth_wind_%c_%02zu.png", component, month + 1);
	return name;
}

template <typename Decode>
std::optional<float> earth_sample_weather_value(const std::unique_ptr<PngImage> &annual,
		const std::array<std::unique_ptr<PngImage>, 12> &months, const ll &position,
		bool use_weather, float totaltime, const BiomeManager *biomemgr, Decode decode,
		bool legacy_annual_black_is_missing = false)
{
	const auto sample = [&](const PngImage *image,
								bool legacy = false) -> std::optional<float> {
		if (!image)
			return std::nullopt;
		const auto pixel = earth_sample_image(*image, position);
		if (!pixel || !fm_earth_climate::valid_pixel(pixel->getRed(), pixel->getGreen(),
							  pixel->getBlue(), pixel->getAlpha(), legacy))
			return std::nullopt;
		return decode(*pixel);
	};
	// Decode before interpolation: temperature, vapor pressure and signed wind
	// components have different encodings. Invalid pixels use a stable fallback.
	auto fallback = sample(annual.get(), legacy_annual_black_is_missing);
	if (!fallback) {
		for (const auto &month : months) {
			fallback = sample(month.get());
			if (fallback)
				break;
		}
	}
	if (!use_weather)
		return fallback;
	const float phase =
			weather::month_phase(totaltime, biomemgr ? biomemgr->year_days : 365);
	const size_t month = static_cast<size_t>(phase);
	const auto first = sample(months[month].get());
	const auto second = sample(months[(month + 1) % 12].get());
	return weather::blend_monthly(first, second, fallback, phase - month);
}
}

void MapgenEarthParams::setDefaultSettings(Settings *settings)
{
	settings->setDefault("mgearth_spflags", flagdesc_mapgen_v7, 0);
	settings->setDefault("mg_params", R"({
		"layer_default_thickness": 1,
		"layer_thickness_multiplier": 1,
		"layers": [
			{"name": "default:clay", "thickness": 2, "y_min": -512, "y_max": 128},
			{"name": "default:sandstone", "thickness": 4, "y_min": -1024, "y_max": 160},
			{"name": "default:desert_sandstone", "thickness": 3, "y_min": -1024, "y_max": 192},
			{"name": "default:gravel", "thickness": 2, "y_min": -2048, "y_max": 256},
			{"name": "default:stone", "thickness": 24},
			{"name": "default:desert_stone", "thickness": 8, "y_min": -4096},
			{"name": "default:silver_sandstone", "thickness": 3, "y_min": -3072, "y_max": 512},
			{"name": "default:stone", "thickness": 18},
			{"name": "default:obsidian", "thickness": 20, "y_max": -2048}
		]
	})");
}

void MapgenEarthParams::readParams(const Settings *settings)
{
	try {
		MapgenV7Params::readParams(settings);
	} catch (...) {
	}
	auto mg_earth = settings->getJson("mg_earth");
	if (!mg_earth.isNull())
		params = mg_earth;
	settings->getS16NoEx("mg_earth_world_elevation_step", world_elevation_step);
}

void MapgenEarthParams::writeParams(Settings *settings) const
{
	settings->setJson("mg_earth", params);
	settings->setS16("mg_earth_world_elevation_step", world_elevation_step);
	try {
		MapgenV7Params::writeParams(settings);
	} catch (...) {
	}
}

///////////////////////////////////////////////////////////////////////////////
/*
// Utility function for converting degrees to radians
long double toRadians(const long double degree)
{
	// cmath library in C++ defines the constant M_PI as the value of pi accurate to 1e-30
	long double one_deg = (M_PI) / 180;
	return (one_deg * degree);
}

long double distance(
		long double lat1, long double long1, long double lat2, long double long2)
{
	DUMP(lat1, long1, lat2, long2);
	// Convert the latitudes and longitudes from degree to radians.
	lat1 = toRadians(lat1);
	long1 = toRadians(long1);
	lat2 = toRadians(lat2);
	long2 = toRadians(long2);

	// Haversine Formula
	long double dlong = long2 - long1;
	long double dlat = lat2 - lat1;

	long double ans =
			pow(sin(dlat / 2), 2) + cos(lat1) * cos(lat2) * pow(sin(dlong / 2), 2);

	ans = 2 * asin(sqrt(ans));

	// Radius of Earth in Kilometers, R = 6371 Use R = 3956 for miles long double R =
	// 6371;
	constexpr double R{6378137.0};

	// Calculate the result
	ans = ans * R;
	return ans;
}
*/

MapgenEarth::MapgenEarth(MapgenEarthParams *params_, EmergeParams *emerge) :
		MapgenV7((MapgenV7Params *)params_, emerge)
{
	ndef = emerge->ndef;
	// mg_params = (MapgenEarthParams *)params_->sparams;
	mg_params = params_;

	const Json::Value &params = mg_params->params;
	// Earth/Arnis supplies surface materials and vegetation. Preserve only the
	// configured underground generation passes from mg_flags.
	flags &= MG_CAVES | MG_DUNGEONS | MG_ORES;

	if (params.get("light", 0).asBool())
		this->flags &= ~MG_LIGHT;

	n_air = MapNode(ndef->getId(params.get("air", "air").asString()), LIGHT_SUN);
	n_water = MapNode(
			ndef->getId(params.get("water_source", "mapgen_water_source").asString()),
			LIGHT_SUN);
	n_stone = MapNode(
			ndef->getId(params.get("stone", "mapgen_stone").asString()), LIGHT_SUN);

	if (params.get("center", Json::Value()).isObject())
		center = {params["center"]["x"].asDouble(), params["center"]["y"].asDouble(),
				params["center"]["z"].asDouble()};

	if (params.get("scale", Json::Value()).isObject())
		scale = {params["scale"]["x"].asDouble(), params["scale"]["y"].asDouble(),
				params["scale"]["z"].asDouble()};

	configureProjection(params);

	earth_layers = params.get("earth_layers", 0).asBool();

	/* todomake test
	static bool shown = 0;
	if (!shown) {
		shown = true;
		std::vector<std::pair<int, int>> a{{0, 0}, {0, 1000}, {1000, 0}, {0, 30000},
				{30000, 0}, {-30000, -30000}, {-30000, 30000}, {30000, -30000},
				{30000, 30000}};

		auto p0 = pos_to_ll(0, 0);
		for (const auto &c : a) {

			// auto p1 = posToLl(30000, 0);
			// auto p2 = posToLl(0, 30000);
			// auto p3 = posToLl(0, 0);
			auto p = pos_to_ll(c.first, c.second);
			auto dist1 = distance(p0.lat, p0.lon, p.lat, p.lon);
			// auto dist2 = distance(p0.lat, p0.lat, p.lat, p.lon);
			auto h = get_height(c.first, c.second);
			DUMP(c.first, c.second, p0, p, dist1, h);
		}
	}
	*/
	/*
	hgt_reader.debug = 1;
	std::vector<std::pair<int, int>> a{
			{0, 0}, {-30000, -30000}, {-30000, 30000}, {30000, -30000}, {30000, 30000}};

	for (const auto &c : a) {

		const auto tc = posToLl(c.first, c.second);
		// DUMP(x, z, tc.lat, tc.lon, center);
		// auto y = hgt_reader.srtmGetElevation(tc.lat, tc.lon);
		// if (!(x % 100) && !(z % 100)) {
		// auto url = std::string{"https://www.google.com/maps/@"} +
		// std::to_string(tc.lat) +"," + std::to_string(tc.lon) + ",11z";
		auto url = std::string{"https://yandex.ru/maps/?ll="} + std::to_string(tc.lon) +
				   "%2C" + std::to_string(tc.lat) + "&z=11";
		auto h = getHeight(c.first, c.second);

		DUMP(h, c.first, c.second, tc.lat, tc.lon, scale, center, url);
	}
	hgt_reader.debug = 0;
*/

	if (!maps_holder) {
		maps_holder = std::make_unique<maps_holder_t>();
	}

	// Optional global climate rasters use the same encoding and alpha mask as
	// WorldClim. They fill missing land pixels, including ocean coverage.
	{
		const auto lock = std::lock_guard(maps_holder->download_lock);
		const auto load = [&](const std::string &name, std::unique_ptr<PngImage> &image) {
			const auto path = maps_holder->data_root + "/" + name;
			if (!image && std::filesystem::exists(path) &&
					std::filesystem::file_size(path))
				image = std::make_unique<PngImage>(path);
		};
		load("earth_global_tavg.png", maps_holder->global_tavg_image);
		for (size_t month = 0; month < 12; ++month) {
			char filename[40];
			std::snprintf(
					filename, sizeof(filename), "earth_global_tavg_%02zu.png", month + 1);
			load(filename, maps_holder->global_tavg_month_images[month]);
		}
	}

	{
		const auto tavg_v2 = maps_holder->data_root + "/earth_tavg_v2.png";
		const auto tavg_img = std::filesystem::exists(tavg_v2)
									  ? tavg_v2
									  : maps_holder->data_root + "/earth_tavg.png";
		if (!std::filesystem::exists(tavg_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!std::filesystem::exists(tavg_img)) {
				multi_http_to_file_cdn("earth", "earth_tavg.png", {});
			}
		}

		if (std::filesystem::exists(tavg_img) && std::filesystem::file_size(tavg_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!maps_holder->tavg_image) {
				maps_holder->tavg_legacy = tavg_img != tavg_v2;
				maps_holder->tavg_image = std::make_unique<PngImage>(tavg_img);
			}
		}

		for (size_t month = 0; month < maps_holder->tavg_month_images.size(); ++month) {
			const auto filename = earth_tavg_month_filename(month);
			const auto month_img = maps_holder->data_root + "/" + filename;
			if (std::filesystem::exists(month_img) &&
					std::filesystem::file_size(month_img) &&
					!maps_holder->tavg_month_images[month]) {
				const auto lock = std::lock_guard(maps_holder->download_lock);
				if (!maps_holder->tavg_month_images[month])
					maps_holder->tavg_month_images[month] =
							std::make_unique<PngImage>(month_img);
			}
		}
	}

	{
		const auto heat_img = maps_holder->data_root + "/earth_heat.png";
		if (!std::filesystem::exists(heat_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!std::filesystem::exists(heat_img)) {
				multi_http_to_file_cdn("earth", "earth_heat.png", {});
			}
		}

		if (std::filesystem::exists(heat_img) && std::filesystem::file_size(heat_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!maps_holder->heat_image) {
				maps_holder->heat_image = std::make_unique<PngImage>(heat_img);
			}
		}
	}

	{
		const auto vapr_v2 = maps_holder->data_root + "/earth_vapr_v2.png";
		const auto vapr_img = std::filesystem::exists(vapr_v2)
									  ? vapr_v2
									  : maps_holder->data_root + "/earth_vapr.png";
		if (!std::filesystem::exists(vapr_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!std::filesystem::exists(vapr_img)) {
				multi_http_to_file_cdn("earth", "earth_vapr.png", {});
			}
		}

		if (std::filesystem::exists(vapr_img) && std::filesystem::file_size(vapr_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!maps_holder->vapr_image) {
				maps_holder->vapr_legacy = vapr_img != vapr_v2;
				maps_holder->vapr_image = std::make_unique<PngImage>(vapr_img);
			}
		}

		for (size_t month = 0; month < maps_holder->vapr_month_images.size(); ++month) {
			const auto filename = earth_vapr_month_filename(month);
			const auto month_img = maps_holder->data_root + "/" + filename;
			if (std::filesystem::exists(month_img) &&
					std::filesystem::file_size(month_img) &&
					!maps_holder->vapr_month_images[month]) {
				const auto lock = std::lock_guard(maps_holder->download_lock);
				if (!maps_holder->vapr_month_images[month])
					maps_holder->vapr_month_images[month] =
							std::make_unique<PngImage>(month_img);
			}
		}
	}

	{
		const auto cloud_img = maps_holder->data_root + "/earth_cloud.png";
		if (!std::filesystem::exists(cloud_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!std::filesystem::exists(cloud_img)) {
				multi_http_to_file_cdn("earth", "earth_cloud.png", {});
			}
		}

		if (std::filesystem::exists(cloud_img) && std::filesystem::file_size(cloud_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!maps_holder->cloud_image) {
				maps_holder->cloud_image = std::make_unique<PngImage>(cloud_img);
			}
		}

		for (size_t month = 0; month < maps_holder->cloud_month_images.size(); ++month) {
			const auto filename = earth_cloud_month_filename(month);
			const auto month_img = maps_holder->data_root + "/" + filename;
			if (std::filesystem::exists(month_img) &&
					std::filesystem::file_size(month_img) &&
					!maps_holder->cloud_month_images[month]) {
				const auto lock = std::lock_guard(maps_holder->download_lock);
				if (!maps_holder->cloud_month_images[month])
					maps_holder->cloud_month_images[month] =
							std::make_unique<PngImage>(month_img);
			}
		}
	}

	const auto load_wind_component = [&](char component,
											 std::unique_ptr<PngImage> &annual_image,
											 auto &month_images) {
		const auto annual_filename = std::string("earth_wind_") + component + ".png";
		const auto annual_img = maps_holder->data_root + "/" + annual_filename;
		if (!std::filesystem::exists(annual_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!std::filesystem::exists(annual_img)) {
				multi_http_to_file_cdn("earth", annual_filename, {});
			}
		}

		if (std::filesystem::exists(annual_img) &&
				std::filesystem::file_size(annual_img)) {
			const auto lock = std::lock_guard(maps_holder->download_lock);
			if (!annual_image)
				annual_image = std::make_unique<PngImage>(annual_img);
		}

		for (size_t month = 0; month < month_images.size(); ++month) {
			const auto filename = earth_wind_month_filename(component, month);
			const auto month_img = maps_holder->data_root + "/" + filename;
			if (std::filesystem::exists(month_img) &&
					std::filesystem::file_size(month_img) && !month_images[month]) {
				const auto lock = std::lock_guard(maps_holder->download_lock);
				if (!month_images[month])
					month_images[month] = std::make_unique<PngImage>(month_img);
			}
		}
	};
	load_wind_component('u', maps_holder->wind_u_image, maps_holder->wind_u_month_images);
	load_wind_component('v', maps_holder->wind_v_image, maps_holder->wind_v_month_images);
}

MapgenEarth::~MapgenEarth()
{
}

bool MapgenEarth::queueVoxeLibreMetadata(
		std::optional<TileOverlayId> tile_id, VoxeLibreGeneratedMetadata metadata)
{
	if (!active_block_data || !vm || !vm->exists(metadata.pos))
		return false;
	if (tile_id) {
		std::shared_ptr<TileOverlay> overlay;
		{
			std::lock_guard<std::mutex> lock(tile_overlay_mutex);
			const auto it = tile_overlays.find(*tile_id);
			if (it == tile_overlays.end())
				return false;
			overlay = it->second;
		}
		std::lock_guard<std::mutex> lock(overlay->mutex);
		if (overlay->closed)
			return false;
		overlay->voxelibre_metadata.push_back(std::move(metadata));
		return true;
	}
	active_block_data->generated_voxelibre_metadata.push_back(std::move(metadata));
	return true;
}

bool MapgenEarth::queueGeneratedSign(
		std::optional<TileOverlayId> tile_id, const v3pos_t &pos, const std::string &text)
{
	// Metadata must only be queued for nodes that were part of this emerge.  Arnis
	// may calculate signs outside the active VM (most commonly above/below its Y
	// range); set_block_absolute then skips the node, so queuing its metadata would
	// make finishBlockMake try to emerge a block recursively and emit warnings.
	if (!active_block_data || !vm || !vm->exists(pos))
		return false;
	if (tile_id) {
		std::shared_ptr<TileOverlay> overlay;
		{
			std::lock_guard<std::mutex> lock(tile_overlay_mutex);
			const auto it = tile_overlays.find(*tile_id);
			if (it == tile_overlays.end())
				return false;
			overlay = it->second;
		}
		std::lock_guard<std::mutex> lock(overlay->mutex);
		if (overlay->closed)
			return false;
		overlay->signs.push_back({pos, text});
		return true;
	}
	active_block_data->generated_signs.push_back({pos, text});
	return true;
}

bool MapgenEarth::queueGeneratedDecal(std::optional<TileOverlayId> tile_id,
		const v3pos_t &pos, std::string texture, int map_id, s8 facing, s8 rotation,
		bool glow)
{
	if (!active_block_data || !vm || !vm->exists(pos))
		return false;
	if (tile_id) {
		std::shared_ptr<TileOverlay> overlay;
		{
			std::lock_guard<std::mutex> lock(tile_overlay_mutex);
			const auto it = tile_overlays.find(*tile_id);
			if (it == tile_overlays.end())
				return false;
			overlay = it->second;
		}
		std::lock_guard<std::mutex> lock(overlay->mutex);
		if (overlay->closed)
			return false;
		overlay->decals.push_back(
				{pos, std::move(texture), map_id, facing, rotation, glow});
		return true;
	}
	active_block_data->generated_decals.push_back(
			{pos, std::move(texture), map_id, facing, rotation, glow});
	return true;
}

bool MapgenEarth::queueGeneratedSchemEntity(std::optional<TileOverlayId> tile_id,
		const v3pos_t &pos, const std::vector<std::uint8_t> &nbt)
{
	if (!active_block_data || !vm || !vm->exists(pos))
		return false;
	if (tile_id) {
		std::shared_ptr<TileOverlay> overlay;
		{
			std::lock_guard<std::mutex> lock(tile_overlay_mutex);
			const auto it = tile_overlays.find(*tile_id);
			if (it == tile_overlays.end())
				return false;
			overlay = it->second;
		}
		std::lock_guard<std::mutex> lock(overlay->mutex);
		if (overlay->closed)
			return false;
		overlay->schematic_entities.push_back({pos, nbt});
		return true;
	}
	active_block_data->generated_schem_entities.push_back({pos, nbt});
	return true;
}

std::optional<MapgenEarth::TileOverlayId> MapgenEarth::beginTileOverlay(
		int min_x, int min_z, int max_x, int max_z)
{
	auto overlay = std::make_shared<TileOverlay>();
	overlay->min_x = min_x;
	overlay->min_z = min_z;
	overlay->max_x = max_x;
	overlay->max_z = max_z;
	const auto id = next_tile_overlay_id.fetch_add(1, std::memory_order_relaxed);
	std::lock_guard<std::mutex> lock(tile_overlay_mutex);
	if (!tile_overlays.emplace(id, std::move(overlay)).second)
		return std::nullopt;
	return id;
}

bool MapgenEarth::writeTileOverlay(
		TileOverlayId id, const v3pos_t &pos, const MapNode &node, bool clear)
{
	std::shared_ptr<TileOverlay> overlay;
	{
		std::lock_guard<std::mutex> lock(tile_overlay_mutex);
		const auto it = tile_overlays.find(id);
		if (it == tile_overlays.end())
			return false;
		overlay = it->second;
	}
	std::lock_guard<std::mutex> lock(overlay->mutex);
	if (overlay->closed)
		return false;
	const TileWriteKey key{pos.X, pos.Y, pos.Z};
	overlay->writes[key] = node;
	if (clear)
		overlay->clears.push_back(key);
	return true;
}

std::optional<MapNode> MapgenEarth::readTileOverlay(
		TileOverlayId id, const v3pos_t &pos) const
{
	std::shared_ptr<TileOverlay> overlay;
	{
		std::lock_guard<std::mutex> lock(
				const_cast<MapgenEarth *>(this)->tile_overlay_mutex);
		const auto it = tile_overlays.find(id);
		if (it == tile_overlays.end())
			return std::nullopt;
		overlay = it->second;
	}
	std::lock_guard<std::mutex> lock(overlay->mutex);
	if (overlay->closed)
		return std::nullopt;
	const auto it = overlay->writes.find({pos.X, pos.Y, pos.Z});
	return it == overlay->writes.end() ? std::nullopt
									   : std::optional<MapNode>(it->second);
}

bool MapgenEarth::mergeTileOverlay(
		TileOverlayId id, const std::shared_ptr<TileOverlayMergeState> &state)
{
	std::shared_ptr<TileOverlay> overlay;
	{
		std::lock_guard<std::mutex> lock(tile_overlay_mutex);
		const auto it = tile_overlays.find(id);
		if (it == tile_overlays.end())
			return false;
		overlay = it->second;
	}
	if (!vm)
		return false;
	{
		// The VM is shared by all tile results. Workers may build overlays in
		// parallel, but the caller merges them in Rust's deterministic tile order.
		std::lock_guard<std::mutex> merge_lock(tile_overlay_merge_mutex);
		std::lock_guard<std::mutex> overlay_lock(overlay->mutex);
		if (overlay->closed)
			return false;
		overlay->closed = true;
		std::lock_guard<std::mutex> state_lock(state->mutex);
		for (const auto &key : overlay->clears) {
			const bool authoritative = key.x >= overlay->min_x &&
									   key.x <= overlay->max_x &&
									   key.z >= overlay->min_z && key.z <= overlay->max_z;
			const auto own_write = overlay->writes.find(key);
			if (authoritative && (own_write == overlay->writes.end() ||
										 own_write->second.getContent() == CONTENT_AIR))
				state->cleared.insert(key);
		}
		for (const auto &[key, node] : overlay->writes) {
			const v3pos_t pos{key.x, key.y, key.z};
			if (!vm->exists(pos))
				continue;
			if (state->cleared.contains(key)) {
				vm->setNode(pos, MapNode(CONTENT_AIR));
				continue;
			}
			const bool authoritative = key.x >= overlay->min_x &&
									   key.x <= overlay->max_x &&
									   key.z >= overlay->min_z && key.z <= overlay->max_z;
			// A tile owns its core and overwrites it. Its halo only supplies writes
			// missed by the adjacent tile, matching Rust's WorldToModify::merge:
			// preserve an earlier neighbor's non-air result, but fill remaining air.
			if (!authoritative && vm->getNode(pos).getContent() != CONTENT_AIR)
				continue;
			vm->setNode(pos, node);
		}
		if (active_block_data) {
			for (const auto &sign : overlay->signs)
				active_block_data->generated_signs.push_back({sign.pos, sign.text});
			for (const auto &decal : overlay->decals)
				active_block_data->generated_decals.push_back({decal.pos, decal.texture,
						decal.map_id, decal.facing, decal.rotation, decal.glow});
			for (const auto &entity : overlay->schematic_entities)
				active_block_data->generated_schem_entities.push_back(
						{entity.pos, entity.nbt});
			for (const auto &metadata : overlay->voxelibre_metadata)
				active_block_data->generated_voxelibre_metadata.push_back(metadata);
		}
	}
	{
		std::lock_guard<std::mutex> lock(tile_overlay_mutex);
		const auto it = tile_overlays.find(id);
		if (it != tile_overlays.end() && it->second == overlay)
			tile_overlays.erase(it);
	}
	return true;
}

void MapgenEarth::discardTileOverlay()
{
	std::lock_guard<std::mutex> lock(tile_overlay_mutex);
	tile_overlays.clear();
}

//////////////////////// Map generator

MapNode MapgenEarth::layers_get(float value, float max)
{
	const auto layer_index =
			rangelim((unsigned int)myround((value / max) * layers_node_size), 0,
					layers_node_size - 1);
	return layers_node[layer_index];
}

MapNode MapgenEarth::earth_layer_get(
		pos_t x, pos_t y, pos_t z, pos_t surface_y, float heat)
{
	if (!earth_layers) {
		return layers_get(0, 1);
	}

	if (layers_node_size <= 1)
		return n_stone;

	const auto depth = surface_y - y;
	const bool oceanic = surface_y < water_level - 8;
	const bool lowland = surface_y < water_level + 12;
	const bool mountain = surface_y > water_level + 120;
	const double terrain_lift = std::clamp((surface_y - water_level) / 180.0, 0.0, 1.8);
	const bool exposed_bedrock = mountain || terrain_lift > 0.35;
	const bool cold = heat < 0;

	if (depth <= 1 && !exposed_bedrock)
		return layers_node.front();

	const double sx = static_cast<double>(x);
	const double sz = static_cast<double>(z);
	const double seed_phase = static_cast<double>(seed & 0xfffff) * 0.00001;

	const double fold_angle =
			seed_phase * 0.73 + std::sin((sx + sz) * 0.00008 + seed_phase) * 0.7;
	const double ca = std::cos(fold_angle);
	const double sa = std::sin(fold_angle);
	const double along = sx * ca + sz * sa;
	const double across = -sx * sa + sz * ca;

	const double fold_noise = std::sin(along * 0.00055 + seed_phase) * 0.55 +
							  std::sin(along * 0.00017 - seed_phase * 1.7) * 0.45;
	const double fold_width = 36.0 + (0.5 + 0.5 * fold_noise) * 124.0;
	const double fold_amplitude = (8.0 + terrain_lift * 48.0) * (oceanic ? 0.55 : 1.0);
	constexpr double pi = 3.14159265358979323846;
	const double chevron =
			std::asin(std::sin(across / fold_width + fold_noise * 1.5)) * (2.0 / pi);
	const double fold_arch = chevron * fold_amplitude;

	const double layer_thickness = 4.0 + (0.5 + 0.5 * fold_noise) * 10.0;
	const double plane_dip = 0.003 + terrain_lift * 0.018;
	const double regional_dip =
			along * 0.003 + across * plane_dip + fold_noise * (7.0 + terrain_lift * 10.0);
	const double shear_width = 18.0 + (1.0 - std::min(1.0, terrain_lift)) * 42.0;
	const double shear = std::asin(std::sin((across + along * 0.35) / shear_width +
											seed_phase * 2.4)) *
						 (2.0 / pi);
	const double shear_offset = shear * terrain_lift * 18.0;

	double stratigraphic_depth =
			static_cast<double>(depth) + regional_dip + fold_arch + shear_offset;

	if (depth < 4) {
		stratigraphic_depth *= oceanic ? 0.15 : (exposed_bedrock ? 0.85 : 0.25);
	} else if (depth < 24) {
		stratigraphic_depth *= oceanic ? 0.35 : (exposed_bedrock ? 0.85 : 0.55);
	}

	if (lowland)
		stratigraphic_depth -= 6.0;
	if (oceanic && depth > 24)
		stratigraphic_depth += 10.0;
	if (mountain)
		stratigraphic_depth += std::min(28.0, (surface_y - water_level) * 0.10);
	if (cold && depth < 12)
		stratigraphic_depth -= 4.0;

	const int layer_count = static_cast<int>(layers_node_size);
	int folded_index =
			static_cast<int>(std::floor(stratigraphic_depth / layer_thickness));
	folded_index %= layer_count;
	if (folded_index < 0)
		folded_index += layer_count;

	const double hardening =
			std::clamp(std::log1p(static_cast<double>(depth)) / 18.0 +
							   (oceanic ? 0.08 : 0.0) + (mountain ? 0.08 : 0.0),
					0.0, 0.70);
	const int layer_index =
			std::clamp(static_cast<int>(std::llround(folded_index * (1.0 - hardening) +
													 (layer_count - 1) * hardening)),
					0, layer_count - 1);
	return layers_node[layer_index];
}

/*
namespace farmesh
{
// Display-only sea coverage. Never use this to choose generated world nodes.
inline std::optional<pos_t> farWaterSampleY(
		pos_t y, pos_t terrain_y, pos_t sea_y, block_step_t step)
{
	if (!step || step >= FARMESH_STEP_MAX || terrain_y > sea_y || y < terrain_y)
		return {};

	// Far cells extend downward from their sampled Y. Keep the cell containing
	// the sea surface even when its sample lies above sea level. Include terrain
	// rounded to sea level by coarse elevation data, giving water priority over
	// its climate-derived ground material in the distant preview.
	const s64 cell_size = s64{1} << step;
	if (static_cast<s64>(y) - sea_y >= cell_size)
		return {};
	return std::min(y, sea_y);
}
}
*/

bool MapgenEarth::visible(
		const v3pos_t &p, std::optional<pos_t> surface_y, block_step_t step)
{
	if (projection.curved) {
		const auto sample = sampleEarth(p);
		return sample.altitude <= projectedElevation(sample, step);
	}
	return p.Y <= surface_y.value_or(get_height(p.X, p.Z, step));
}

MapNode MapgenEarth::visible_content(
		const v3pos_t &p, bool use_weather, block_step_t step)
{
	const auto valid = [](content_t content) {
		return content != CONTENT_IGNORE && content != CONTENT_UNKNOWN &&
			   content != CONTENT_AIR;
	};
	const auto node_or = [&valid](const MapNode &node, const MapNode &fallback) {
		return valid(node.getContent()) ? node : fallback;
	};

	const auto sample = sampleEarth(p);
	const double surface_altitude = projection.curved ? projectedElevation(sample, step)
													  : get_height(p.X, p.Z, step);
	const auto surface_y = earth_altitude_node(surface_altitude);
	// Far water owns the coarse sea-surface cell, including rounded zero
	// elevation. This affects visibility only; get_height/generateTerrain keep
	// their original elevations and world materials.

	//const auto far_water_y = farmesh::farWaterSampleY(p.Y, surface_y, water_level, step);
	//const auto solid = !far_water_y && visible(p, surface_y, step);
	//const auto water = far_water_y.has_value() || visible_water_level(p);

	// A distant ocean cell can sample below the seabed. Its visible shell is
	// still water; do not let coarse sampling replace oceans with land.
	const auto solid = projection.curved ? sample.altitude <= surface_altitude &&
												   surface_altitude > water_level
										 : visible(p, surface_y, step);
	const auto water = visible_water_level(p);
	if (!solid && !water) {
		return visible_transparent;
	}

	const float timeofday = env ? env->getTimeOfDayF() : 0.0f;
	const float totaltime = env ? env->getGameTime() * env->m_time_of_day_speed : 0.0f;
	const bool weather = use_weather && env && env->m_use_weather;
	v3pos_t climate_p(p.X, solid ? surface_y : water_level, p.Z);
	if (projection.curved) {
		const auto surface = projection.place(
				sample.lat, sample.lon, solid ? surface_altitude : water_level);
		climate_p = {earth_altitude_node(surface.X), earth_altitude_node(surface.Y),
				earth_altitude_node(surface.Z)};
	}
	const auto heat = calcBlockHeat(climate_p, seed, timeofday, totaltime, weather);

	// Match the sea-level water column filled by generateTerrain().
	if (!solid && water) {
		// Curved preview cells represent the sea surface even when their sample
		// lies deep below it. Ice selection must use that same surface altitude.
		const double ice_altitude = projection.curved ? water_level : sample.altitude;
		if (heat < 0 && ice_altitude > heat / 3 && valid(c_ice))
			return MapNode(c_ice, LIGHT_SUN);
		return node_or(n_water, visible_water);
	}

	if (solid) {
		// use_weather selects live/monthly adjustments. Even when it is false,
		// the annual Earth climate maps still determine the surface material.
		const auto humidity =
				calcBlockHumidity(climate_p, seed, timeofday, totaltime, weather);
		return visible_surface_by_climate(heat, humidity);
	}

	return visible_transparent;
}

//constexpr double EARTH_RADIUS = 6378137.0;
//constexpr double EQUATOR_LEN = EARTH_RADIUS * 3.14159265358979323846 * 2;

constexpr double EQUATOR_LEN{40075696.0};
ll MapgenEarth::pos_to_ll(const pos_t x, const pos_t z) const
{
	if (projection.curved)
		throw std::logic_error("Curved Earth coordinates require pos_to_ll(v3pos_t)");
	const auto lon = ((ll_t)x * scale.X) / (EQUATOR_LEN / 360.0) + center.X;
	const auto lat = ((ll_t)z * scale.Z) / (EQUATOR_LEN / 360.0) + center.Z;
	if (lat < 90 && lat > -90 && lon < 180 && lon > -180) {
		return {(ll_t)lat, (ll_t)lon};
	} else {
		return {89.9999, 0};
	}
}
ll MapgenEarth::pos_to_ll(const v3pos_t &p) const
{
	if (!projection.curved)
		return pos_to_ll(p.X, p.Z);
	const auto sample = sampleEarth(p);
	return {sample.lat, sample.lon};
}

v2pos_t MapgenEarth::ll_to_pos(const ll &l) const
{
	const auto projected = ll_to_pos3(l);
	return v2pos_t(projected.X, projected.Z);
}

v3pos_t MapgenEarth::ll_to_pos3(const ll &l, double altitude) const
{
	if (projection.curved) {
		const auto projected = projection.place(l.lat, l.lon, altitude);
		return v3pos_t(static_cast<pos_t>(std::llround(projected.X)),
				static_cast<pos_t>(std::llround(projected.Y)),
				static_cast<pos_t>(std::llround(projected.Z)));
	}
	return v3pos_t(static_cast<pos_t>((l.lon - center.X) * (EQUATOR_LEN / 360) / scale.X),
			static_cast<pos_t>(std::llround(altitude)),
			static_cast<pos_t>((l.lat - center.Z) * (EQUATOR_LEN / 360) / scale.Z));
}

pos_t MapgenEarth::get_height(pos_t x, pos_t z, block_step_t step)
{
	if (projection.curved)
		return projectedGroundLevel({x, z}, step);
	const auto tc = pos_to_ll(x, z);
	const auto y = maps_holder->hgt_reader.get(
			tc.lat, tc.lon, step, mg_params->world_elevation_step);
	return ceil(y / scale.Y) - center.Y;
}

EarthHorizontalKey MapgenEarth::horizontalKey() const
{
	return {node_min.X, node_min.Z, node_max.X, node_max.Z};
}

pos_t MapgenEarth::cachedOrComputeTerrainMaxY()
{
	const EarthHorizontalKey key = horizontalKey();
	{
		std::lock_guard<std::mutex> lock(maps_holder->vertical_bounds_lock);
		const auto found = maps_holder->vertical_bounds.find(key);
		if (found != maps_holder->vertical_bounds.end() && found->second.terrain_cached)
			return found->second.terrain_max_y;
	}

	pos_t maximum = std::numeric_limits<pos_t>::lowest();
	for (pos_t z = node_min.Z; z <= node_max.Z; ++z)
		for (pos_t x = node_min.X; x <= node_max.X; ++x)
			maximum = std::max(maximum, get_height(x, z, 0));

	std::lock_guard<std::mutex> lock(maps_holder->vertical_bounds_lock);
	auto &bounds = maps_holder->vertical_bounds[key];
	if (!bounds.terrain_cached) {
		bounds.terrain_max_y = maximum;
		bounds.terrain_cached = true;
	}
	const pos_t result = bounds.terrain_max_y;
	// Keep this acceleration cache bounded independently from the PBF LRU.
	if (maps_holder->vertical_bounds.size() > 2048)
		maps_holder->vertical_bounds.erase(maps_holder->vertical_bounds.begin());
	return result;
}

std::optional<pos_t> MapgenEarth::cachedAuthoredMaxY() const
{
	const EarthHorizontalKey key = horizontalKey();
	std::lock_guard<std::mutex> lock(maps_holder->vertical_bounds_lock);
	const auto found = maps_holder->vertical_bounds.find(key);
	if (found == maps_holder->vertical_bounds.end())
		return std::nullopt;
	return found->second.authored_max_y;
}

void MapgenEarth::cacheAuthoredMaxY(pos_t max_y)
{
	const EarthHorizontalKey key = horizontalKey();
	std::lock_guard<std::mutex> lock(maps_holder->vertical_bounds_lock);
	auto &cached = maps_holder->vertical_bounds[key].authored_max_y;
	if (!cached || max_y > *cached)
		cached = max_y;
}

void MapgenEarth::fillChunkWithAir()
{
	if (!vm)
		return;
	const auto extent = vm->m_area.getExtent();
	for (pos_t z = node_min.Z; z <= node_max.Z; ++z) {
		for (pos_t x = node_min.X; x <= node_max.X; ++x) {
			u32 index = vm->m_area.index(x, node_min.Y, z);
			for (pos_t y = node_min.Y; y <= node_max.Y; ++y) {
				vm->m_data[index] = n_air;
				vm->m_area.add_y(extent, index, 1);
			}
		}
	}
}

pos_t MapgenEarth::getSpawnLevelAtPoint(v2pos_t p)
{
	if (projection.curved) {
		const auto y = projectedGroundLevel(p, 0);
		if (y >= MAX_MAP_GENERATION_LIMIT - 2 ||
				visible_water_level({p.X, static_cast<pos_t>(y + 1), p.Y}))
			return MAX_MAP_GENERATION_LIMIT;
		return y + 2;
	}
	return std::max(2, get_height(p.X, p.Y, 0) + 2);
}

pos_t MapgenEarth::getGroundLevelAtPoint(v2pos_t p)
{
	// Flat far meshes and other surface queries need Earth's elevation too.
	return getGroundLevelAtPointStep(p, 0);
}

pos_t MapgenEarth::getGroundLevelAtPointStep(const v2pos_t &p, block_step_t step)
{
	return get_height(p.X, p.Y, step); // + MGV6_AVERAGE_MUD_AMOUNT;
}

int MapgenEarth::generateTerrain()
{
	if (projected_terrain)
		return (this->*projected_terrain)();
	const auto high_land = [&](pos_t height) {
		return double(height) - double(water_level) > 1000.0 / std::abs(scale.Y);
	};
	const int water_pressure =
			liquid_pressure > 0
					? std::clamp(itemgroup_get(ndef->get(n_water).groups, "pressure"), 0,
							  int(ndef->get(n_water).getMaxLevel(true)))
					: 0;
	bool need_procedural = false;
	bool need_floatlands = false;
	for (pos_t z = node_min.Z; z <= node_max.Z; ++z) {
		for (pos_t x = node_min.X; x <= node_max.X; ++x) {
			const auto height = get_height(x, z, 0);
			need_procedural |= high_land(height);
			const auto &[bottom, top] = earth_floatland_bounds(height, scale.Y, *sp);
			need_floatlands |= (spflags & MGV7_FLOATLANDS) && node_max.Y > bottom &&
							   node_min.Y <= top;
		}
	}

	pos_t stone_surface_max_y = -MAX_MAP_GENERATION_LIMIT;
	if (need_procedural) {
		// Earth places floatlands separately at its surface-relative altitude.
		const auto saved_spflags = spflags;
		spflags &= ~MGV7_FLOATLANDS;
		stone_surface_max_y = MapgenV7::generateTerrain();
		spflags = saved_spflags;
	}

	std::unique_ptr<Noise> earth_floatland_noise;
	if (need_floatlands) {
		NoiseParams earth_floatland_params = sp->np_floatland;
		// Keep Earth floatlands sparser than the standard v7 distribution.
		earth_floatland_params.offset -= 0.35f;
		earth_floatland_params.scale *= 0.75f;
		earth_floatland_noise = std::make_unique<Noise>(
				&earth_floatland_params, seed, csize.X, csize.Y + 2, csize.Z);
		earth_floatland_noise->noiseMap3D(node_min.X, node_min.Y - 1, node_min.Z);
	}

	const auto em = vm->m_area.getExtent();
	for (pos_t z = node_min.Z; z <= node_max.Z; ++z) {
		for (pos_t x = node_min.X; x <= node_max.X; ++x) {
			const auto heat =
					m_emerge->env->m_use_weather
							? m_emerge->env->getServerMap().updateBlockHeat(m_emerge->env,
									  v3pos_t(x, node_max.Y, z), nullptr, &heat_cache)
							: 0;
			const auto height = get_height(x, z, 0);
			const bool procedural = high_land(height);
			const auto &[bottom, top] = earth_floatland_bounds(height, scale.Y, *sp);
			const double taper = std::clamp(double(sp->floatland_taper), 1.0,
					std::max(1.0, (top - bottom) / 2.0));
			u32 i = vm->m_area.index(x, node_min.Y, z);
			for (pos_t y = node_min.Y; y <= node_max.Y; ++y) {
				if (earth_floatland_noise && y > bottom && y <= top) {
					float float_offset = 0.0f;
					if (y > top - taper)
						float_offset = std::pow((y - (top - taper)) / taper,
											   sp->float_taper_exp) *
									   4.0f;
					else if (y < bottom + taper)
						float_offset = std::pow((bottom + taper - y) / taper,
											   sp->float_taper_exp) *
									   4.0f;
					const u32 index3d = (z - node_min.Z) * zstride_1u1d +
										(x - node_min.X) +
										(y - (node_min.Y - 1)) * ystride;
					if (earth_floatland_noise->result[index3d] + sp->floatland_density -
									float_offset >=
							0.0f) {
						vm->m_data[i] = Mapgen_features::layers_get(index3d);
						stone_surface_max_y = std::max(stone_surface_max_y, y);
					} else {
						vm->m_data[i] = n_air;
					}
				} else if (!procedural) {
					if (y <= height) {
						if (!vm->m_data[i])
							vm->m_data[i] = earth_layer_get(x, y, z, height, heat);
						stone_surface_max_y = std::max(stone_surface_max_y, y);
					} else {
						vm->m_data[i] = y <= water_level ? n_water : n_air;
						if (water_pressure && y <= 0 && y <= water_level) {
							const int depth = static_cast<int>(std::min<double>(
									water_pressure, double(water_level) - double(y)));
							vm->m_data[i].addLevel(ndef, depth, true);
						}
					}
				}
				vm->m_area.add_y(em, i, 1);
			}
		}
	}
	return stone_surface_max_y;
}

int lat_start(ll_t lat_dec)
{
	return floor(lat_dec);
}

int lon_start(ll_t lon_dec)
{
	return floor(lon_dec);
}

int long2tilex(double lon, int z)
{
	return (int)(floor((lon + 180.0) / 360.0 * (1 << z)));
}

int lat2tiley(double lat, int z)
{
	double latrad = lat * M_PI / 180.0;
	return (int)(floor((1.0 - asinh(tan(latrad)) / M_PI) / 2.0 * (1 << z)));
}

double tilex2long(int x, int z)
{
	return x / (double)(1 << z) * 360.0 - 180;
}

double tiley2lat(int y, int z)
{
	double n = M_PI - 2.0 * M_PI * y / (double)(1 << z);
	return 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));
}

const auto floor01 = [](const auto &v, const float &div) { return floor(v * div) / div; };

//const auto ceil01 = [](const auto &v, const float &div) { return ceil(v * div) / div; };

auto bbox_to_string(const auto &start, const auto &end)
{
	std::stringstream bboxs;
	bboxs << start.lon << "," << start.lat << "," << end.lon << "," << end.lat;
	return bboxs.str();
}

auto make_bbox(const auto &tc, auto div)
{
	const ll start{floor01(tc.lat, div), floor01(tc.lon, div)};
	const ll end{floor01(tc.lat + (1.0 / div), div), floor01(tc.lon + (1.0 / div), div)};
	const auto bbox = bbox_to_string(start, end);
	return std::make_tuple(bbox, start, end);
}

void MapgenEarth::generateBuildings()
{
	// Arnis currently assumes a flat X/Z ground plane. Disable the complete
	// authored-building pipeline for curved projections until local gravity and
	// tangent-frame placement are implemented.
	if (projection.curved)
		return;
#if USE_OSMIUM
	TimeTaker timer("earth buildings", {}, PRECISION_MILLI);
	std::string use_file;
	try {

		//#define FILE_INCLUDED 1
		//#include "earth/osmium-inl.h"
		constexpr auto extra = MAP_BLOCKSIZE * 2;
		auto coord_min = pos_to_ll({static_cast<pos_t>(node_min.X - extra),
				static_cast<pos_t>(node_min.Y - extra),
				static_cast<pos_t>(node_min.Z - extra)});
		auto coord_max = pos_to_ll({static_cast<pos_t>(node_max.X + extra),
				static_cast<pos_t>(node_max.Y + extra),
				static_cast<pos_t>(node_max.Z + extra)});
		if (projection.curved) {
			const auto regions = projection.coverage(
					earth_node_position(node_min - v3pos_t(extra, extra, extra)),
					earth_node_position(node_max + v3pos_t(extra, extra, extra)));
			coord_min = {90, 180};
			coord_max = {-90, -180};
			for (const auto &region : regions) {
				coord_min.lat = std::min(coord_min.lat, region.min_lat);
				coord_min.lon = std::min(coord_min.lon, region.min_lon);
				coord_max.lat = std::max(coord_max.lat, region.max_lat);
				coord_max.lon = std::max(coord_max.lon, region.max_lon);
			}
		}
		static const auto folder = maps_holder->data_root;
		const auto lat_dec = lat_start(coord_min.lat);
		const auto lon_dec = lon_start(coord_min.lon);

		static const auto timestamp = []() {
			std::string ts = "latest";
			g_settings->getNoEx("earth_movisda_timestamp", ts);
			return ts;
		}();
		char buff[100];
		std::snprintf(buff, sizeof(buff), "%c%02d%c%03d-%s.osm.pbf",
				lat_dec >= 0 ? 'N' : 'S', abs(lat_dec), lon_dec > 0 ? 'W' : 'E',
				abs(lon_dec), timestamp.c_str());
		const std::string filename = buff;
		const auto base_full_name = folder + DIR_DELIM + filename;
		if (!std::filesystem::exists(base_full_name)) {
			const auto lock = std::lock_guard(maps_holder->osm_http_lock);
			if (!std::filesystem::exists(base_full_name)) {
				const auto url = "https://osm.download.movisda.io/grid/" + filename;
				multi_http_to_file_cdn("movisda_grid", filename, {url});
			}
		}

		use_file = base_full_name;
		std::string bbox;
		{
			const auto try_extract = [](const auto &path_name, const auto &bbox,
											 const auto &filename) {
				if (std::filesystem::exists(filename)) {
					return true;
				}
				const auto lock = std::lock_guard(maps_holder->osm_extract_lock);
				if (std::filesystem::exists(filename)) {
					return true;
				}

				// Osmium opens the output without truncating an existing file. A
				// previous interrupted extraction can leave this temporary file
				// behind, which makes subsequent extractions fail (notably in
				// Emscripten's persistent filesystem).
				const auto temporary = filename + ".tmp";
				std::error_code remove_error;
				std::filesystem::remove(temporary, remove_error);
				if (remove_error) {
					return false;
				}

#if USE_OSMIUM_TOOL
				{
					verbosestream << "Extracting " << bbox << "\n";
					CommandExtract extract{{}};
					const std::vector<std::string> arguments{"--output-format", "pbf",
							"--strategy", "smart", "--option", "types=any", "--option",
							"complete-partial-relations=0", "--bbox", bbox, "--output",
							temporary, path_name};
					extract.setup(arguments);
					extract.run();
				}
#else
				{
					std::stringstream cmd;
					cmd << "osmium extract --output-format pbf --strategy smart --option types=any --option complete-partial-relations=0"
						<< "--bbox " << bbox << " --output " << temporary << " "
						<< path_name;
					exec_to_string(cmd.str());
				}
#endif

				if (!std::filesystem::exists(temporary)) {
					return false;
				}

				std::error_code error_code;
				std::filesystem::rename(temporary, filename, error_code);
				return !error_code.value();
			};

			// A 0.01-degree extract is large enough to cover adjacent mapgen
			// chunks (including the authored-geometry halo) while remaining a
			// practical unit to parse and retain once. hdl shares its immutable
			// parsed elements and flood fills for every chunk that resolves to this
			// same extract path. Only edge-crossing chunks need the exact bbox.
			for (auto div = 10; div <= 100; div *= 10) {
				std::error_code ec;
				// const auto size = std::filesystem::file_size(use_file, ec);
				if (ec) {
					break;
				};

				auto [bbox_next, bb_start, bb_end] = make_bbox(coord_min, div);
				const auto bbox_to_filename = [](const auto &bbox_next, const auto div) {
					auto filename_next = folder + DIR_DELIM + "extract." +
										 std::to_string(div) + "." + bbox_next +
										 ".osm.pbf";
					return filename_next;
				};
				auto filename_next = bbox_to_filename(bbox_next, div);

				if (!(bb_start.lat <= coord_min.lat && bb_start.lon <= coord_min.lon &&
							bb_end.lat >= coord_max.lat && bb_end.lon >= coord_max.lon)) {
					// Keep the last covering aligned extract. A chunk crossing a
					// 0.01-degree boundary can still share its 0.1-degree parent tile
					// with neighboring chunks.
					continue;
				}

				if (!try_extract(use_file, bbox_next, filename_next)) {
					break;
				}

				if (div >= 1000) {
					maps_holder->files_to_delete.emplace_back(filename_next);
				}

				use_file = filename_next;
				bbox = bbox_next;
			}

			// Only chunks crossing the coarsest aligned boundary need an exact
			// extract. Do this once, after trying all reusable tile sizes.
			if (bbox.empty()) {
				bbox = bbox_to_string(coord_min, coord_max);
				const auto filename_exact =
						folder + DIR_DELIM + "extract.100000." + bbox + ".osm.pbf";
				if (!try_extract(use_file, bbox, filename_exact))
					throw std::runtime_error("failed to extract OSM chunk " + bbox);
				use_file = filename_exact;
			}
		}

		if (std::filesystem::exists(use_file) && std::filesystem::file_size(use_file)) {
			const auto lock = std::lock_guard{maps_holder->osm_bbox_lock};
			if (!maps_holder->osm_bbox.contains(bbox)) {
				const auto osm = earth_osmium_detail::make_handler(this, use_file, bbox);
				//const auto lock = maps_holder->osm_bbox.lock_unique_rec();
				if (!maps_holder->osm_bbox.contains(bbox)) {
					maps_holder->osm_bbox.emplace(bbox, osm);
				}
			}
		}

		maps_holder_t::osm_ptr hdlr;
		{
			auto lock = std::unique_lock{maps_holder->osm_bbox_lock};
			if (const auto &cached = maps_holder->osm_bbox.get(bbox))
				hdlr = cached.value();
		}
		// Keep a shared reference while unlocked: another emerge thread may
		// otherwise evict this LRU entry before apply() returns.
		if (hdlr)
			hdlr->apply(this);
	} catch (const std::exception &ex) {
		warningstream << node_min << " : " << ex.what() << " file=" << use_file << "\n";
	}

	verbosestream << "Buildings stat: " << node_min << " .. " << node_max << " "
				  << " set=" << stat.set << " miss=" << stat.miss
				  << " level=" << stat.level << " check=" << stat.check
				  << " fill=" << stat.fill << " per=" << timer.getTimerTime()
				  << " mh=" << maps_holder->osm_bbox.size() << "\n";
	stat.clean();
#endif
}

/*
Heat data:
https://search.earthdata.nasa.gov/search/granules?p=C1276812859-GES_DISC&pg[0][v]=f&pg[0][gsk]=-start_date&g=G3503129918-GES_DISC&ff=Map%20Imagery&tl=1038183927.842!5!!&fsm0=Clouds&fst0=Atmosphere&long=2.3696682464454994&zoom=2.8910241901494977
https://gibs-a.earthdata.nasa.gov/wmts/epsg4326/best/wmts.cgi?TIME=2025-03-01&layer=MERRA2_2m_Air_Temperature_Monthly&style=default&tilematrixset=2km&Service=WMTS&Request=GetTile&Version=1.0.0&Format=image%2Fpng&TileMatrix=0&TileCol=0&TileRow=0

Snow data:
https://cmr.earthdata.nasa.gov/search/concepts/C3050353608-NSIDC_CPRD.html
https://gibs-a.earthdata.nasa.gov/wmts/epsg4326/best/wmts.cgi?TIME=2025-03-01&layer=MODIS_Terra_L3_Snow_Cover_Monthly_Average_Pct&style=default&tilematrixset=2km&Service=WMTS&Request=GetTile&Version=1.0.0&Format=image%2Fpng&TileMatrix=0&TileCol=0&TileRow=0
*/

weather::heat_t MapgenEarth::calcBlockHeat(const v3pos_t &p, uint64_t seed,
		float timeofday, float totaltime, bool use_weather)
{
	if (maps_holder) {
		const auto temperature = earth_sample_weather_value(maps_holder->tavg_image,
				maps_holder->tavg_month_images, pos_to_ll(p), use_weather, totaltime,
				m_emerge->biomemgr, earth_pixel_to_tavg_celsius,
				maps_holder->tavg_legacy);
		if (temperature) {
			const float heat = earth_apply_heat_adjustments(*temperature,
					climatePosition(p), m_emerge->biomemgr, timeofday, use_weather);
			return weather::heat_value(heat);
		}
	}

	const auto position = pos_to_ll(p);
	if (maps_holder) {
		const auto global = earth_sample_weather_value(maps_holder->global_tavg_image,
				maps_holder->global_tavg_month_images, position, use_weather, totaltime,
				m_emerge->biomemgr, earth_pixel_to_tavg_celsius);
		if (global)
			return weather::heat_value(earth_apply_heat_adjustments(*global,
					climatePosition(p), m_emerge->biomemgr, timeofday, use_weather));
	}
	const float estimate = fm_earth_climate::temperature(
			position.lat, totaltime, m_emerge->biomemgr->year_days, use_weather);
	return weather::heat_value(earth_apply_heat_adjustments(
			estimate, climatePosition(p), m_emerge->biomemgr, timeofday, use_weather));
}

weather::humidity_t MapgenEarth::calcBlockHumidity(const v3pos_t &p, uint64_t seed,
		float timeofday, float totaltime, bool use_weather)
{
	if (maps_holder) {
		float humidity = 0.0f;
		bool have_humidity = false;

		const auto vapor = earth_sample_weather_value(maps_holder->vapr_image,
				maps_holder->vapr_month_images, pos_to_ll(p), use_weather, totaltime,
				m_emerge->biomemgr, earth_pixel_to_vapr_kpa, maps_holder->vapr_legacy);
		if (vapor && *vapor >= 0.0f) {
			const float heat = calcBlockHeat(p, seed, timeofday, totaltime, use_weather);
			const float saturation_kpa = weather::saturation(heat);
			humidity = 100.0f * *vapor / saturation_kpa;
			if (use_weather) {
				humidity += m_emerge->biomemgr->weather_humidity_daily *
							(sin(cycle_shift(timeofday, -0.1) * M_PI) - 0.5f);
			}
			have_humidity = true;
		}

		if (!have_humidity) {
			humidity = fm_earth_climate::humidity(pos_to_ll(p).lat);
			have_humidity = true;
		}

		const auto cloud = earth_sample_weather_value(maps_holder->cloud_image,
				maps_holder->cloud_month_images, pos_to_ll(p), use_weather, totaltime,
				m_emerge->biomemgr, earth_pixel_to_cloud_percent);
		if (cloud) {
			const float cloud_percent = *cloud;
			const pos_t surface_y =
					projection.curved
							? earth_altitude_node(projectedElevation(sampleEarth(p), 16))
							: getGroundLevelAtPointStep({p.X, p.Z}, 16);
			if (!have_humidity) {
				humidity = static_cast<float>(
						m_emerge->biomemgr->calcBlockHumidity(climatePosition(p), seed,
								timeofday, totaltime, use_weather, surface_y));
				have_humidity = true;
			}

			const auto *biomemgr = m_emerge->biomemgr;
			const float cloud_y =
					static_cast<float>(biomemgr ? biomemgr->cloud_height : 500);
			const float height_scale = std::max(
					64.0f, std::abs(static_cast<float>(
								   biomemgr ? biomemgr->weather_humidity_height : -250)));
			const float height_above_surface = static_cast<float>(
					weather::relative_height(static_cast<double>(climatePosition(p).Y),
							static_cast<double>(surface_y)));
			const float cloud_base = cloud_y - std::max(90.0f, height_scale * 0.35f);
			const float cloud_core_top = cloud_y + std::max(80.0f, height_scale * 0.45f);
			const float cloud_top = cloud_y + std::max(220.0f, height_scale * 1.10f);
			const float cloud_band =
					earth_smoothstep(cloud_base, cloud_y, height_above_surface) *
					(1.0f - earth_smoothstep(
									cloud_core_top, cloud_top, height_above_surface));
			const float high_air = earth_smoothstep(
					cloud_top, cloud_top + height_scale * 4.8f, height_above_surface);
			const float cloud_strength = earth_smoothstep(12.0f, 82.0f, cloud_percent);
			const float cloud_target =
					std::clamp(58.0f + cloud_percent * 0.42f, 0.0f, 100.0f);
			const float boosted = std::max(humidity, cloud_target);
			humidity += (boosted - humidity) * cloud_band * cloud_strength;
			humidity *= 1.0f - high_air * 0.85f;
			humidity -= high_air * 6.0f;
		}

		if (have_humidity) {
			return static_cast<weather::humidity_t>(
					std::lround(std::clamp(humidity, 0.0f, 100.0f)));
		}
	}

	return m_emerge->biomemgr->calcBlockHumidity(climatePosition(p), seed, timeofday,
			totaltime, use_weather,
			projection.curved
					? earth_altitude_node(projectedElevation(sampleEarth(p), 16))
					: getGroundLevelAtPointStep({p.X, p.Z}, 16));
}

bool MapgenEarth::calcBlockWind(const v3pos_t &p, uint64_t seed, float timeofday,
		float totaltime, bool use_weather, weather::wind_t *wind)
{
	if (!wind || !maps_holder)
		return false;

	const auto position = pos_to_ll(p);
	const auto wind_u = earth_sample_weather_value(maps_holder->wind_u_image,
			maps_holder->wind_u_month_images, position, use_weather, totaltime,
			m_emerge->biomemgr, earth_pixel_to_wind_ms);
	const auto wind_v = earth_sample_weather_value(maps_holder->wind_v_image,
			maps_holder->wind_v_month_images, position, use_weather, totaltime,
			m_emerge->biomemgr, earth_pixel_to_wind_ms);
	if (!wind_u || !wind_v)
		return false;
	const float u = *wind_u;
	const float v = *wind_v;
	if (!std::isfinite(u) || !std::isfinite(v))
		return false;

	*wind = weather::wind_t(u, 0.0f, v);
	return true;
}

maps_holder_t::maps_holder_t() : hgt_reader{data_root}
{
}

maps_holder_t::~maps_holder_t()
{
	for (const auto &file : files_to_delete) {
#if NDEBUG
		std::error_code ec;
		std::filesystem::remove(file, ec);
#endif
	}
};

void MapgenEarth::makeChunk(BlockMakeData *data)
{
	generated_rail_positions.clear();
	// Pre-conditions
	assert(data->vmanip);
	assert(data->nodedef);

	//TimeTaker t("makeChunk");

	this->generating = true;
	this->active_block_data = data;
	this->vm = data->vmanip;
	this->ndef = data->nodedef;

	auto blockpos_min = data->blockpos_min;
	auto blockpos_max = data->blockpos_max;
	node_min = blockpos_min * MAP_BLOCKSIZE;
	node_max = (blockpos_max + v3pos_t(1, 1, 1)) * MAP_BLOCKSIZE - v3pos_t(1, 1, 1);
	full_node_min = (blockpos_min - 1) * MAP_BLOCKSIZE;
	full_node_max = (blockpos_max + 2) * MAP_BLOCKSIZE - v3pos_t(1, 1, 1);

	blockseed = getBlockSeed2(full_node_min, seed);
	const auto finish_generation = [this]() {
		fm_notify_arnis_rails(gennotify, generated_rail_positions);
		this->generating = false;
		this->active_block_data = nullptr;
	};

	if (projection.curved) {
		// Curved chunks have no single Y heightmap or horizontal authored ceiling.
		generateTerrain();
		// Experimental: keep Arnis' global-axis placement until local placement
		// is complete, but actually run it for curved worlds as well.
		generateBuildings();
		if (flags & MG_LIGHT)
			calcLighting(node_min - v3pos_t(0, 1, 0), node_max + v3pos_t(0, 1, 0),
					full_node_min, full_node_max, true);
		// Liquid flow still assumes -Y gravity. Keep projected seas as source
		// nodes until the liquid solver gains local gravity too.
		finish_generation();
		return;
	}

	// Remember which cells belong to this generation, so pressure initialization
	// does not alter water in already generated neighboring mapblocks.
	const int water_pressure =
			liquid_pressure > 0
					? std::clamp(itemgroup_get(ndef->get(n_water).groups, "pressure"), 0,
							  int(ndef->get(n_water).getMaxLevel(true)))
					: 0;
	std::vector<u8> new_cells;
	if (water_pressure) {
		new_cells.resize(vm->m_area.getVolume());
		for (pos_t z = node_min.Z; z <= node_max.Z; ++z)
			for (pos_t x = node_min.X; x <= node_max.X; ++x)
				for (pos_t y = node_min.Y; y <= node_max.Y; ++y) {
					const u32 i = vm->m_area.index(x, y, z);
					new_cells[i] = !vm->m_data[i];
				}
	}
	const auto initialize_authored_water_pressure = [&]() {
		if (!water_pressure)
			return;
		for (pos_t z = node_min.Z; z <= node_max.Z; ++z)
			for (pos_t x = node_min.X; x <= node_max.X; ++x)
				for (pos_t y = node_min.Y; y <= node_max.Y; ++y) {
					const u32 i = vm->m_area.index(x, y, z);
					if (!new_cells[i] ||
							vm->m_data[i].getContent() != n_water.getContent())
						continue;
					int depth = 0;
					bool known_surface = false;
					while (depth < water_pressure &&
							double(y) + depth < full_node_max.Y) {
						const auto above = vm->m_area.index(x, y + depth + 1, z);
						const auto content = vm->m_data[above].getContent();
						if (content != n_water.getContent()) {
							known_surface = content != CONTENT_IGNORE;
							break;
						}
						++depth;
					}
					// If the surface is outside the emerged area, retain any
					// pressure already assigned by base terrain generation.
					if (depth && (depth == water_pressure || known_surface))
						vm->m_data[i].addLevel(ndef, depth, true);
				}
	};

	// High chunks intersecting a floatland band must reach terrain generation.
	bool floatland_chunk = false;
	if (spflags & MGV7_FLOATLANDS) {
		for (pos_t z = node_min.Z; z <= node_max.Z && !floatland_chunk; ++z) {
			for (pos_t x = node_min.X; x <= node_max.X; ++x) {
				const auto [bottom, top] =
						earth_floatland_bounds(get_height(x, z, 0), scale.Y, *sp);
				if (node_max.Y > bottom && node_min.Y <= top) {
					floatland_chunk = true;
					break;
				}
			}
		}
	}

	// Once a horizontal extract has established its conservative authored
	// ceiling, chunks wholly above it are known air and need no Earth/Arnis work.
	if (const auto authored_max = cachedAuthoredMaxY();
			!floatland_chunk && authored_max && node_min.Y > *authored_max &&
			node_min.Y > water_level) {
		fillChunkWithAir();
		finish_generation();
		return;
	}

	const pos_t terrain_max_y = cachedOrComputeTerrainMaxY();
	// fm:
	// Above 1000 metres of terrain clearance, skip even loading authored objects.
	// Compare in metres so the cutoff also respects the Earth's vertical scale.
	if (!floatland_chunk && node_min.Y > water_level &&
			(static_cast<double>(node_min.Y) - terrain_max_y) * scale.Y >
					MAX_BUILDING_HEIGHT) {
		fillChunkWithAir();
		finish_generation();
		return;
	}
	// ===

	// On the first high chunk the authored ceiling may not exist yet. Avoid the
	// base-terrain Y loop and let generateBuildings parse just enough to compute
	// that ceiling; hdl::apply rejects the chunk before flood-fill/generation if
	// it is also above every authored object.
	if (!floatland_chunk && node_min.Y > terrain_max_y && node_min.Y > water_level) {
		fillChunkWithAir();
		generateBuildings();

		if (const auto authored_max = cachedAuthoredMaxY();
				authored_max && node_min.Y > *authored_max) {
			finish_generation();
			return;
		}

		// A tall authored object may intersect this otherwise-air chunk.
		initialize_authored_water_pressure();
		updateLiquid(&data->transforming_liquid, full_node_min, full_node_max);
		if (flags & MG_LIGHT)
			calcLighting(node_min - v3pos_t(0, 1, 0), node_max + v3pos_t(0, 1, 0),
					full_node_min, full_node_max, true);
		finish_generation();
		return;
	}

	//freeminer:
	layers_prepare(node_min, node_max);
	cave_prepare(node_min, node_max, sp->paramsj.get("cave_indev", -100).asInt());
	//==========

	// Generate base and mountain terrain
	pos_t stone_surface_max_y = generateTerrain();

	// Create heightmap
	updateHeightmap(node_min, node_max);

	// Caves and dungeons need current-chunk biome data even when Earth skips
	// biome terrain placement. This also sets the origin for point lookups.
	if (flags & (MG_BIOMES | MG_CAVES | MG_DUNGEONS))
		biomegen->calcBiomeNoise(node_min);

	if (flags & MG_BIOMES) {
		generateBiomes();
	} else if (flags & MG_CAVES) {
		// Populate the cave column lookup without replacing Earth's nodes.
		biomegen->getBiomes(heightmap, node_min);
	}

	// Generate tunnels, caverns and large randomwalk caves
	if (flags & MG_CAVES) {
		// Generate tunnels first as caverns confuse them
		generateCavesNoiseIntersection(stone_surface_max_y);

		// Generate caverns
		bool near_cavern = false;
		if (spflags & MGV7_CAVERNS)
			near_cavern = generateCavernsNoise(stone_surface_max_y);

		// Generate large randomwalk caves
		if (near_cavern)
			// Disable large randomwalk caves in this mapchunk by setting
			// 'large cave depth' to world base. Avoids excessive liquid in
			// large caverns and floating blobs of overgenerated liquid.
			generateCavesRandomWalk(stone_surface_max_y, -MAX_MAP_GENERATION_LIMIT);
		else
			generateCavesRandomWalk(stone_surface_max_y, large_cave_depth);
	}

	// Generate the registered ores
	if (flags & MG_ORES)
		m_emerge->oremgr->placeAllOres(this, blockseed, node_min, node_max);

	// Generate dungeons
	if (flags & MG_DUNGEONS)
		generateDungeons(stone_surface_max_y);

	// Generate the registered decorations
	if (flags & MG_DECORATIONS)
		m_emerge->decomgr->placeAllDecos(this, blockseed, node_min, node_max);

	// Sprinkle some dust on top after everything else was generated
	if (flags & MG_BIOMES)
		dustTopNodes();

	if (!floatland_chunk)
		generateBuildings();

	// Update liquids
	initialize_authored_water_pressure();
	updateLiquid(&data->transforming_liquid, full_node_min, full_node_max);

	// Calculate lighting
	// Limit floatland shadows
	bool propagate_shadow = !floatland_chunk;

	if (flags & MG_LIGHT)
		calcLighting(node_min - v3pos_t(0, 1, 0), node_max + v3pos_t(0, 1, 0),
				full_node_min, full_node_max, propagate_shadow);

	finish_generation();
}
