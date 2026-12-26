#pragma once

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "../../irr_v2d.h"

namespace arnis
{

struct XZPoint;

struct XZ : public v2s32
{
	XZ(int x, int z) : v2s32{x, z} {}
	XZ(const XZ &other) noexcept : v2s32{other.X, other.Y} {}
	XZ(XZ &&other) noexcept : v2s32{other.X, other.Y} {}
	XZ &operator=(const XZ &other) noexcept
	{
		X = other.X;
		Y = other.Y;
		return *this;
	}
	XZ &operator=(XZ &&other) noexcept { return operator=(other); }
	operator XZPoint();
	int &x = X;
	int &z = Y;
};
struct XZPoint : public XZ
{
	XZPoint() noexcept : XZ(0, 0) {}					 //= default;
	XZPoint(const XZPoint &p) noexcept : XZ{p.x, p.z} {} //=  default;
	XZPoint(XZPoint &&p) noexcept : XZ{p.x, p.z} {}		 //= default;
	XZPoint(int x, int z) : XZ{x, z} {}
	XZPoint &operator=(const XZPoint &other) noexcept
	{
		XZ::operator=(other);
		return *this;
	}
	XZPoint &operator=(XZPoint &&other) noexcept
	{
		XZ::operator=(other);
		return *this;
	}
	static XZPoint new_point(int x_, int z_) { return XZPoint(x_, z_); }
};

inline XZ::operator XZPoint()
{
	return XZPoint{X, Y};
}

struct tags_t : public std::unordered_map<std::string, std::string>
{
	using base_type = std::unordered_map<std::string, std::string>;
	using base_type::base_type;

	tags_t() = default;
	tags_t(std::initializer_list<base_type::value_type> values) : base_type(values) {}

	std::string get(const std::string &k) const
	{
		if (const auto it = find(k); it != end())
			return it->second;
		return {};
	}
};

// Way geometry repeats many untagged nodes and may repeat the same tagged node
// across several ways. Keep node tags optional and share tagged maps until a
// processor mutates them, matching the Rust NodeTags copy-on-write storage.
class NodeTags
{
public:
	using map_type = tags_t;
	using const_iterator = map_type::const_iterator;
	using iterator = map_type::const_iterator;

	NodeTags() = default;
	NodeTags(tags_t tags) { assign(std::move(tags)); }
	NodeTags &operator=(tags_t tags)
	{
		assign(std::move(tags));
		return *this;
	}

	const_iterator begin() const { return view().begin(); }
	const_iterator end() const { return view().end(); }
	const_iterator begin() { return view().begin(); }
	const_iterator end() { return view().end(); }
	const_iterator find(const std::string &key) const { return view().find(key); }
	const_iterator find(const std::string &key) { return view().find(key); }
	bool contains(const std::string &key) const { return view().contains(key); }
	bool empty() const { return view().empty(); }
	std::size_t size() const { return view().size(); }
	const std::string &at(const std::string &key) const { return view().at(key); }
	std::string &at(const std::string &key) { return writable().at(key); }
	std::string &operator[](const std::string &key) { return writable()[key]; }
	std::string &operator[](std::string &&key) { return writable()[std::move(key)]; }

	template <typename... Args>
	auto emplace(Args &&...args)
	{
		return writable().emplace(std::forward<Args>(args)...);
	}
	template <typename... Args>
	auto insert_or_assign(Args &&...args)
	{
		return writable().insert_or_assign(std::forward<Args>(args)...);
	}
	template <typename... Args>
	auto insert(Args &&...args)
	{
		return writable().insert(std::forward<Args>(args)...);
	}
	std::size_t erase(const std::string &key) { return writable().erase(key); }
	void clear()
	{
		if (m_tags)
			writable().clear();
	}
	std::string get(const std::string &key) const { return view().get(key); }
	operator const tags_t &() const { return view(); }
	const tags_t &read_view() const { return view(); }
	tags_t &mutable_view() { return writable(); }

private:
	void assign(tags_t tags)
	{
		m_tags = tags.empty() ? nullptr : std::make_shared<tags_t>(std::move(tags));
	}
	const tags_t &view() const
	{
		static const tags_t empty_tags;
		return m_tags ? *m_tags : empty_tags;
	}
	tags_t &writable()
	{
		if (!m_tags)
			m_tags = std::make_shared<tags_t>();
		else if (m_tags.use_count() != 1)
			m_tags = std::make_shared<tags_t>(*m_tags);
		return *m_tags;
	}

	std::shared_ptr<tags_t> m_tags;
};

struct ProcessedNode
{
	std::uint64_t id;
	NodeTags tags;
	int x;
	int z;
	// Projected surface anchor. Flat generators may leave this at zero.
	int y = 0;
	// Retain source geometry for geographic prepasses; projected integer X/Z can
	// collapse narrow rings and change containment/suppression decisions.
	double latitude = std::numeric_limits<double>::quiet_NaN();
	double longitude = std::numeric_limits<double>::quiet_NaN();
	XZ xz() const { return {x, z}; }
};
struct ProcessedWay
{
	std::uint64_t id;
	std::vector<ProcessedNode> nodes;
	tags_t tags;
	// Preserve source topology even when osmium cannot resolve a node's
	// location. Geographic prepasses need endpoint IDs to close split rings;
	// unresolved coordinates are still omitted from rendered geometry.
	std::vector<std::uint64_t> source_node_refs;
};

enum class ProcessedMemberRole
{
	Outer,
	Inner,
	Part
};
struct ProcessedMember
{
	ProcessedMemberRole role;
	// Rust stores relation members as Arc<ProcessedWay>. Share their geometry
	// across relations instead of copying every member's node vector for each
	// relation that references it.
	std::shared_ptr<ProcessedWay> way;

	ProcessedMember(ProcessedWay value, ProcessedMemberRole member_role) :
			role(member_role), way(std::make_shared<ProcessedWay>(std::move(value)))
	{
	}
	ProcessedMember(std::shared_ptr<ProcessedWay> value,
			ProcessedMemberRole member_role) : role(member_role), way(std::move(value))
	{
	}
};

struct ProcessedMemberRef
{
	std::string type;
	std::uint64_t id;
	std::string role;
};

struct ProcessedRelation
{
	std::uint64_t id;
	tags_t tags;
	std::vector<ProcessedMember> members;
	// Raw member identities preserve nested relation roles for OSM prepasses.
	std::vector<ProcessedMemberRef> source_members;
};

using variant_t = std::variant<ProcessedNode, ProcessedWay, ProcessedRelation>;

//enum class ElementType { Node, Way };
enum class ElementType : uint8_t
{
	Node,
	Way,
	Relation
};

class ProcessedElement : public variant_t
{
public:
	using Type = ElementType;

	ProcessedElement(ProcessedNode const &n) : variant_t(n) {}

	ProcessedElement(ProcessedWay const &w) : variant_t(w) {}

	ProcessedElement(ProcessedRelation const &r) : variant_t(r) {}

	bool is_node() const noexcept { return std::holds_alternative<ProcessedNode>(*this); }

	bool is_way() const noexcept { return std::holds_alternative<ProcessedWay>(*this); }

	bool is_relation() const noexcept
	{
		return std::holds_alternative<ProcessedRelation>(*this);
	}

	ProcessedNode const &as_node() const
	{
		if (!is_node()) {
			throw std::runtime_error("ProcessedElement: not a Node");
		}
		return std::get<ProcessedNode>(*this);
	}

	ProcessedWay const &as_way() const
	{
		if (!is_way()) {
			throw std::runtime_error("ProcessedElement: not a Way");
		}
		return std::get<ProcessedWay>(*this);
	}

	ProcessedWay &as_way()
	{
		if (!is_way()) {
			throw std::runtime_error("ProcessedElement: not a Way");
		}
		return std::get<ProcessedWay>(*this);
	}

	ProcessedRelation const &as_relation() const
	{
		if (!is_relation()) {
			throw std::runtime_error("ProcessedElement: not a Relation");
		}
		return std::get<ProcessedRelation>(*this);
	}

	ProcessedRelation &as_relation()
	{
		if (!is_relation()) {
			throw std::runtime_error("ProcessedElement: not a Relation");
		}
		return std::get<ProcessedRelation>(*this);
	}

	std::uint64_t id() const noexcept
	{
		if (is_node()) {
			return std::get<ProcessedNode>(*this).id;
		} else if (is_way()) {
			return std::get<ProcessedWay>(*this).id;
		} else { // relation
			return std::get<ProcessedRelation>(*this).id;
		}
	}

	const tags_t &tags() const
	{
		if (is_node()) {
			return as_node().tags;
		} else if (is_way()) {
			return as_way().tags;
		}
		return as_relation().tags;
	}

	inline static const std::vector<ProcessedNode> dummy_nodes{};
	const std::vector<ProcessedNode> &nodes() const
	{
		if (is_way())
			return as_way().nodes;
		return dummy_nodes;
	}

	static ProcessedElement FromNode(const ProcessedNode &n)
	{
		ProcessedElement e(n);
		return e;
	}

	static ProcessedElement FromWay(const ProcessedWay &w)
	{
		ProcessedElement e(w);
		return e;
	}

	static ProcessedElement FromRelation(const ProcessedRelation &r)
	{
		return ProcessedElement(r);
	}

	const std::string &kind() const noexcept
	{
		static const std::string node_kind = "node";
		static const std::string way_kind = "way";
		static const std::string relation_kind = "relation";
		return is_node() ? node_kind : is_way() ? way_kind : relation_kind;
	}

	std::optional<std::string> tag(const std::string &key) const
	{
		auto it = tags().find(key);
		if (it != tags().end()) {
			return std::optional<std::string>(it->second);
		}
		return std::optional<std::string>();
	}

	std::optional<ProcessedNode> first_node() const
	{
		if (is_node())
			return as_node();
		if (is_way() && !as_way().nodes.empty()) {
			return std::optional<ProcessedNode>(as_way().nodes.front());
		}
		return std::optional<ProcessedNode>();
	}

	const std::vector<ProcessedNode> &nodes_vec() const
	{
		static const std::vector<ProcessedNode> empty_vec{};
		if (is_way()) {
			return as_way().nodes;
		}
		return empty_vec;
	}
};

}
