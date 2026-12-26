#pragma once

#include "arnis_types.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace arnis
{
// Prefer the parser's extract-wide anchor when a streamed chunk contains only
// part of an OSM element; otherwise use the same signed integer centroid as Rust.
inline std::optional<std::pair<int, int>> model_element_anchor(
		const ProcessedElement &element)
{
	const auto &tags = element.tags();
	if (const auto found = tags.find("arnis:model_footprint"); found != tags.end()) {
		std::array<int, 6> values{};
		std::string_view raw = found->second;
		bool valid = true;
		for (std::size_t i = 0; i < values.size(); ++i) {
			while (!raw.empty() && raw.front() == ' ')
				raw.remove_prefix(1);
			const auto end = raw.find(' ');
			const auto token = raw.substr(0, end);
			const auto [ptr, error] =
					std::from_chars(token.data(), token.data() + token.size(), values[i]);
			if (token.empty() || error != std::errc{} ||
					ptr != token.data() + token.size()) {
				valid = false;
				break;
			}
			if (end == std::string_view::npos) {
				raw = {};
				if (i + 1 != values.size())
					valid = false;
				break;
			}
			raw.remove_prefix(end + 1);
		}
		while (!raw.empty() && raw.front() == ' ')
			raw.remove_prefix(1);
		if (valid && raw.empty())
			return std::pair{values[0], values[1]};
	}

	std::int64_t sum_x = 0, sum_z = 0, count = 0;
	const auto add = [&](const ProcessedNode &node) {
		sum_x += node.x;
		sum_z += node.z;
		++count;
	};
	if (element.is_node())
		return std::pair{element.as_node().x, element.as_node().z};
	if (element.is_way()) {
		for (const auto &node : element.as_way().nodes)
			add(node);
	} else if (element.is_relation()) {
		for (const auto &member : element.as_relation().members)
			for (const auto &node : member.way->nodes)
				add(node);
	}
	if (count == 0)
		return std::nullopt;
	return std::pair{static_cast<int>(sum_x / count), static_cast<int>(sum_z / count)};
}
} // namespace arnis
