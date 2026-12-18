#include "studio/imports.hpp"
#include "models/construction.hpp"
#include "authoring_building.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <set>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace worldloom::apps::construction::authoring_building {
namespace {

using core::Value;
using sub_detail::DecI64;
using core::common_detail::ReadString;
using Point = std::array<int, 3>;

constexpr int kMaxStructures = 3;
constexpr std::size_t kMaxCells = 192;
struct Shape {
    const char* key;
    const char* title;
    int minimum_height, minimum_depth;
    bool height_at_most_width;
};

constexpr std::array<Shape,4> kShapes{{
    {"platform","平台",1,1,false}, {"arch","拱门",4,1,false},
    {"stairs","台阶",2,1,true}, {"shelter","棚屋",4,3,false}
}};

struct Range {
    int low, high;

    std::string Description() const {
        return std::to_string(low) + " 至 " + std::to_string(high);
    }

    Value Schema() const {
        return Value(Value::Object{{"type", Value("integer")}, {"minimum", DecI64(low)}, {"maximum", DecI64(high)}});
    }

    bool Read(const Value& row, std::string_view key, int& out) const {
        const auto* field = core::Member(row, key);
        std::int64_t number{};
        if (!field || !std::holds_alternative<core::Decimal>(field->data) ||
            !sub_detail::ReadI64Json(row, key, number) || number < low || number > high) return false;
        out = static_cast<int>(number);
        return true;
    }
};

constexpr Range kX{-11, 11}, kZ{-8, 8}, kWidth{3, 9}, kDepth{1, 7}, kHeight{1, 7};

std::string Limits(int dimensions) {
    auto text = "偏移和尺寸均为整数，x 为中心偏移 " + kX.Description() +
                "，宽 " + kWidth.Description() + "，高 " + kHeight.Description();
    if (dimensions == 2) return text + "，z=0，depth=1";
    return text + "，z 为中心偏移 " + kZ.Description() + "，深 " + kDepth.Description();
}

struct Building {
    std::string shape;
    int x{}, z{}, width{}, depth{}, height{};
    std::uint16_t material{};

    bool Read(const Value& row, const package::construction::GenericContentCatalog& catalog, std::string& error) {
        std::string key;
        const auto* entries = std::get_if<Value::Object>(&row.data);
        if (!entries || entries->size() != 7 || !ReadString(row, "shape", shape) ||
            !ReadString(row, "material", key)) {
            error = "请指定平台、拱门、台阶或棚屋，以及材料、位置和尺寸";
            return false;
        }
        const auto spec=std::find_if(kShapes.begin(),kShapes.end(),[&](const auto& item){return shape==item.key;});
        if (spec==kShapes.end()) { error="请选择可用的建筑类型"; return false; }
        const auto* cell = catalog.FindCellByKey(key);
        if (!cell || !UsableMaterial(*cell)) {
            error = "请从世界包的建筑材料中选择普通实心方块";
            return false;
        }
        material = cell->id;
        if (!kX.Read(row, "x", x) || !kZ.Read(row, "z", z) || !kWidth.Read(row, "width", width) ||
            !kDepth.Read(row, "depth", depth) || !kHeight.Read(row, "height", height)) {
            error = Limits(catalog.dimensions);
            return false;
        }
        if (catalog.dimensions == 2 && (z != 0 || depth != 1)) {
            error = "二维建筑的 z 必须为 0，深度必须为 1";
            return false;
        }
        if (height < spec->minimum_height) {
            error=std::string(spec->title)+"至少需要 "+std::to_string(spec->minimum_height)+" 格高度";
            return false;
        }
        if (catalog.dimensions == 3 && depth < spec->minimum_depth) {
            error=std::string(spec->title)+"至少需要 "+std::to_string(spec->minimum_depth)+" 格深度";
            return false;
        }
        if (spec->height_at_most_width && height > width) {
            error=std::string(spec->title)+"高度不能超过宽度";
            return false;
        }
        return true;
    }

    // Rise 1 is the first layer above the highest terrain in the footprint.
    // Lower layers extend the footings to the local surface on each slope.
    bool Fill(int dx, int dz, int rise, bool is3d) const {
        const bool end = dx == 0 || dx == width - 1;
        const bool side = dz == 0 || dz == depth - 1;
        if (shape == "stairs") return rise <= 1 + dx * (height - 1) / (width - 1);
        if (shape == "platform") return rise == height || (end && side);
        if (shape == "arch") {
            // A side-on world has no depth axis for walking through the arch.
            if (!is3d && dx == 0 && rise >= 1 && rise <= 2) return false;
            return end || rise == height || (width >= 5 && rise == height - 1 && (dx == 1 || dx == width - 2));
        }
        if (rise <= 1 || rise == height) return true;
        const bool entrance = is3d ? dz == 0 && std::abs(2 * dx - (width - 1)) <= 1 : dx == 0;
        return !(entrance && rise <= 3) && (end || (is3d && side));
    }
};

struct Occupant {
    double x, y, z, half_x, half_y, half_z;

    bool Intersects(int cx, int cy, int cz, bool is3d) const {
        return x + half_x > cx && x - half_x < cx + 1.0 && y + half_y > cy && y - half_y < cy + 1.0 &&
               (!is3d || (z + half_z > cz && z - half_z < cz + 1.0));
    }
};

struct Layout {
    std::vector<std::pair<Point, int>> blocks;
    std::set<Point> entrances;
    std::set<std::pair<int, int>> footprints;
};

struct Site {
    const package::construction::GenericSpatialProjectionAdapter& projection;
    const bool is3d;
    const int origin, up, bottom, top;
    std::vector<Occupant> occupants;
    std::set<std::array<core::i64, 3>> reserved;

    explicit Site(const HostedWorldSession& initial)
        : projection(*package::construction::Context(View(initial).generic_shared)->grid), is3d(projection.Dimensions() == 3),
          origin(is3d ? 0 : projection.Generator().Width() / 2), up(is3d ? 1 : -1),
          bottom(is3d ? 0 : 1 - projection.Generator().Height()),
          top(is3d ? projection.PartitionSize()[1] - 1 : 0) {
        using namespace package::construction::GenericWorldFields;
        const auto& generator = projection.Generator();
        // Reserve the generic join rule's spawn even before a player joins this instance.
        const int spawn = is3d ? 8 : origin;
        const auto surface = is3d ? generator.SurfaceHeight3D(spawn, spawn) : generator.SurfaceY2D(spawn);
        occupants.push_back({spawn + 0.5, surface + 2.0 * up, is3d ? spawn + 0.5 : 0.0, 0.35, 0.9, 0.35});
        for (const auto& cell : package::construction::Context(View(initial).generic_shared)->generated_block_entities)
            reserved.insert({cell[0], cell[1], cell[2]});
        const auto snapshot = View(initial).definition_session->Runtime().FilteredSnapshot(View(initial).SnapshotFilter());
        for (const auto& [id, row] : snapshot.entities) {
            const auto tag = snapshot.ReadField(id, kClassTag);
            const auto* name = tag ? std::get_if<std::string>(&tag->StorageValue()) : nullptr;
            if (!name || snapshot.ReadField(id, kAlive) == kernel::PropertyValue(false)) continue;
            const auto integer = [&](core::u32 key) -> core::i64 {
                const auto it = row.fields.find(key);
                const auto* n = it == row.fields.end() ? nullptr : std::get_if<core::i64>(&it->second.StorageValue());
                return n ? *n : 0;
            };
            if (*name == "block_entity" || *name == "station" || *name == "signal_node") {
                reserved.insert({integer(kCellX), integer(kCellY), integer(kCellZ)});
                continue;
            }
            if (*name != "player" && *name != "npc" && *name != "mob" && *name != "fauna" &&
                *name != "boss" && *name != "actor") continue;
            const auto number = [&](core::u32 key) {
                const auto it = row.fields.find(key);
                const auto* n = it == row.fields.end() ? nullptr : std::get_if<core::f64>(&it->second.StorageValue());
                return n ? *n : static_cast<double>(integer(key));
            };
            occupants.push_back({number(kPosX), number(kPosY), number(kPosZ), (std::max)(0.35, number(kHalfX)),
                                 (std::max)(0.9, number(kHalfY)), (std::max)(0.35, number(kHalfZ))});
        }
    }

    bool Clear(int x, int y, int z, const Layout& layout) const {
        if (reserved.contains({x, y, z}) || layout.entrances.contains({x, y, z})) return false;
        const auto& field = projection.Field();
        const auto [coord, lx, ly, lz, index] = field.Locate(x, y, z);
        if (const auto* part = field.FindPartition(coord)) {
            const auto& layers = part->layers;
            return !layers[0].Get(index) && !layers[1].Get(index) && !layers[2].Get(index) &&
                   !(driver::NormalizePackageSignalLight(layers[3].Get(index)) >> 16);
        }
        const auto sample = projection.Generator().SampleAt(x, y, z);
        if (sample.wall || sample.fluid_type) return false;
        if (!sample.fg_cell) return true;
        // Only the generator's own passive ground cover may give way to construction.
        const auto& catalog = projection.Catalog();
        const auto* cell = catalog.FindCell(sample.fg_cell);
        return cell && !cell->solid && !cell->hazardous && !cell->interactive && !cell->liquid &&
               cell->block_entity_kind.empty() && std::any_of(catalog.biomes.begin(), catalog.biomes.end(),
                   [&](const auto& biome) { return sample.fg_cell == biome.flora_grass_cell ||
                       sample.fg_cell == biome.flora_primary_cell || sample.fg_cell == biome.flora_secondary_cell; });
    }

    bool Plan(const Building& building, Layout& layout, std::string& error) const {
        auto& blocks = layout.blocks;
        const int left = origin + building.x - building.width / 2;
        const int front = building.z - building.depth / 2;
        const auto& generator = projection.Generator();
        if (!is3d && (left < 0 || left + building.width > generator.Width())) {
            error = "建筑超出世界边界，请调整水平偏移";
            return false;
        }
        int highest = bottom;
        std::vector<Point> ground;
        for (int dz = 0; dz < building.depth; ++dz) {
            for (int dx = 0; dx < building.width; ++dx) {
                const int x = left + dx, z = front + dz;
                if (!layout.footprints.emplace(x, z).second) {
                    error = "建筑范围重叠，请拉开中心距离";
                    return false;
                }
                int level = up * (is3d ? generator.SurfaceHeight3D(x, z) : generator.SurfaceY2D(x));
                const int limit = (std::max)(bottom, level - static_cast<int>(kMaxCells));
                while (level >= limit && level <= top && Clear(x, level * up, z, layout)) --level;
                if (level < limit || level > top || reserved.contains({x, level * up, z}) ||
                    layout.entrances.contains({x, level * up, z})) {
                    error = "找不到可用地基，请改选位置";
                    return false;
                }
                const auto support = projection.QueryCell(x, level * up, z);
                if (!support.solid || support.fluid || support.hazardous) {
                    error = "需要干燥、可承重的地面，请移动建筑";
                    return false;
                }
                highest = (std::max)(highest, level);
                ground.push_back({x, level, z});
            }
        }
        if (highest + building.height > top) {
            error = "建筑顶部超出世界边界，请降低高度";
            return false;
        }
        if (building.shape == "shelter" || (!is3d && building.shape == "arch")) {
            const int first = is3d ? left + (building.width - 1) / 2 : left - 1;
            const int last = is3d ? left + building.width / 2 : first;
            const int z = is3d ? front - 1 : 0;
            const int sill = highest + (building.shape == "arch" ? 0 : 1);
            for (int x = first; x <= last; ++x) {
                for (int rise : {1, 2}) {
                    const int y = (sill + rise) * up;
                    const Point entry{x, y, z};
                    if ((!is3d && x < 0) || !Clear(x, y, z, layout) ||
                        std::any_of(blocks.begin(), blocks.end(), [&](const auto& block) { return block.first == entry; })) {
                        error = "入口外侧被挡住，请为通行留出一格";
                        return false;
                    }
                    layout.entrances.insert(entry);
                }
            }
        }
        for (const auto& [x, surface, z] : ground) {
            for (int level = surface + 1; level <= highest + building.height; ++level) {
                const int y = up * level;
                if (!Clear(x, y, z, layout)) {
                    error = "地形、设施或其他编辑占用了建筑空间，请移动建筑或缩小尺寸";
                    return false;
                }
                if (!building.Fill(x - left, z - front, level - highest, is3d)) continue;
                if (std::any_of(occupants.begin(), occupants.end(),
                        [&](const auto& actor) { return actor.Intersects(x, y, z, is3d); })) {
                    error = "建筑会挡住角色或出生点，请调整位置或高度";
                    return false;
                }
                if (blocks.size() >= kMaxCells) {
                    error = "包含地基的建筑总量超过 " + std::to_string(kMaxCells) + " 格，请减少数量或尺寸";
                    return false;
                }
                blocks.emplace_back(Point{x, y, z}, building.material);
            }
        }
        return true;
    }
};

const Value::Array* ReadStructures(const HostedWorldSession& initial, const Value& structures, std::string& error) {
    error.clear();
    const auto* list = std::get_if<Value::Array>(&structures.data);
    if (!list || list->size() > kMaxStructures) {
        error = "structures 应为最多包含 " + std::to_string(kMaxStructures) + " 座建筑的数组";
        return nullptr;
    }
    if (list->empty()) return list;
    if (!View(initial).definition_session || !package::construction::Context(View(initial).generic_shared) || !View(initial).projection ||
        package::construction::Context(View(initial).generic_shared)->grid != View(initial).projection ||
        View(initial).definition_session->ProjectionAdapter() != View(initial).projection ||
        (View(initial).projection->Dimensions() != 2 && View(initial).projection->Dimensions() != 3)) {
        error = "当前世界没有可建造的方块空间";
        return nullptr;
    }
    return list;
}

std::vector<std::array<int, 3>> Neighbours(const Building& building, bool is3d) {
    std::vector<std::array<int, 3>> candidates;
    for (int z = is3d ? kZ.low : 0; z <= (is3d ? kZ.high : 0); ++z) {
        for (int x = kX.low; x <= kX.high; ++x) {
            const int dx = x - building.x, dz = z - building.z;
            if (dx || dz) candidates.push_back({dx * dx + dz * dz, z, x});
        }
    }
    std::sort(candidates.begin(), candidates.end());
    return candidates;
}

} // namespace

bool UsableMaterial(const package::construction::GenericCellDef& cell) noexcept {
    return cell.id && !cell.key.empty() && cell.solid && !cell.platform && !cell.liquid && !cell.fluid_type &&
           !cell.hazardous && !cell.interactive && cell.block_entity_kind.empty() && !cell.toggle_pair_id &&
           cell.hardness < 255;
}

Value Schema(const Value::Array& materials, int dimensions, bool annotated) {
    Value::Array keys, shapes, required;
    for (const auto& material : materials) {
        std::string key;
        std::uint64_t id{};
        if (ReadString(material, "key", key) && !key.empty() && sub_detail::ReadU64Json(material, "id", id) && id)
            keys.emplace_back(std::move(key));
    }
    Value::Object labels, constraints;
    for (const auto& shape : kShapes) {
        shapes.emplace_back(shape.key);
        if (!annotated) continue;
        labels.emplace_back(shape.key,Value(shape.title));
        constraints.emplace_back(shape.key,Value(Value::Object{
            {"minimum_height",DecI64(shape.minimum_height)},
            {"minimum_depth",DecI64(dimensions == 2 ? 1 : shape.minimum_depth)},
            {"height_at_most_width",Value(shape.height_at_most_width)}}));
    }
    for (auto field : {"shape", "material", "x", "z", "width", "depth", "height"}) required.emplace_back(field);
    const auto limit = keys.empty() ? 0 : kMaxStructures;
    Value::Object material{{"type", Value("string")}};
    if (!keys.empty()) material.emplace_back("enum", Value(std::move(keys)));
    Value::Object properties{
        {"shape", Value(Value::Object{{"type", Value("string")}, {"enum", Value(std::move(shapes))}})},
        {"material", Value(std::move(material))}, {"x", kX.Schema()},
        {"z", (dimensions == 2 ? Range{0,0} : kZ).Schema()}, {"width", kWidth.Schema()},
        {"depth", (dimensions == 2 ? Range{1,1} : kDepth).Schema()}, {"height", kHeight.Schema()}};
    if (annotated) {
        constexpr std::array titles{"类型","材料","左右偏移","前后偏移","宽度","深度","高度"};
        for (std::size_t i=0; i<properties.size(); ++i) {
            auto& spec=std::get<Value::Object>(properties[i].second.data);
            spec.emplace_back("title",Value(titles[i]));
            if (properties[i].first=="shape") spec.emplace_back("enum_labels",Value(std::move(labels)));
        }
    }
    Value::Object item{{"type", Value("object")}, {"properties", Value(std::move(properties))},
                       {"required", Value(std::move(required))}, {"additionalProperties", Value(false)}};
    Value::Object schema{{"type",Value("array")},{"maxItems",DecI64(limit)},{"items",Value(std::move(item))}};
    if (annotated) {
        schema.emplace_back("title",Value("开局建筑"));
        schema.emplace_back("max_cells",DecI64(limit ? static_cast<core::i64>(kMaxCells) : 0));
        schema.emplace_back("constraints",Value(std::move(constraints)));
    }
    return Value(std::move(schema));
}

bool PlaceNearby(const HostedWorldSession& initial, Value& structures, std::string& error) {
    const auto* list = ReadStructures(initial, structures, error);
    if (!list || list->empty()) return list != nullptr;
    const Site site(initial);
    std::array<Building, kMaxStructures> buildings;
    std::array<std::string, kMaxStructures> conflicts;
    Layout original;
    std::size_t minimum = 0;
    for (std::size_t i = 0; i < list->size(); ++i) {
        auto& building = buildings[i];
        if (!building.Read((*list)[i], site.projection.Catalog(), error)) {
            error = "第 " + std::to_string(i + 1) + " 座建筑，" + error;
            return false;
        }
        // Even on level ground these blocks are required. No offset can shrink them.
        for (int x = 0; x < building.width; ++x)
            for (int z = 0; z < building.depth; ++z)
                for (int h = 1; h <= building.height; ++h)
                    if (building.Fill(x, z, h, site.is3d)) ++minimum;
        if (minimum > kMaxCells) {
            error = "建筑本体超过 " + std::to_string(kMaxCells) + " 格，请减少数量或尺寸";
            return false;
        }
        auto trial = original;
        if (site.Plan(building, trial, conflicts[i])) original = std::move(trial);
    }
    if (std::all_of(conflicts.begin(), conflicts.end(), [](const auto& why) { return why.empty(); })) return true;

    // Retain valid original sites. Check the exact input order, including doors,
    // with one bounded scan per displaced building, never a Cartesian product.
    Layout placed;
    for (std::size_t i = 0; i < list->size(); ++i) {
        auto& building = buildings[i];
        if (conflicts[i].empty()) {
            if (!site.Plan(building, placed, error)) return false;
            continue;
        }
        const auto fits_later = [&](Layout layout, std::string& reason) {
            for (std::size_t j = i + 1; j < list->size(); ++j)
                if (conflicts[j].empty() && !site.Plan(buildings[j], layout, reason)) return false;
            return true;
        };
        bool found = false;
        std::string reason;
        for (const auto& [distance, z, x] : Neighbours(building, site.is3d)) {
            building.x = x;
            building.z = z;
            auto trial = placed;
            if (!site.Plan(building, trial, reason) || !fits_later(trial, reason)) continue;
            placed = std::move(trial);
            found = true;
            break;
        }
        if (!found) {
            error = "第 " + std::to_string(i + 1) + " 座建筑附近没有可用位置，" + conflicts[i];
            return false;
        }
    }
    auto& rows = std::get<Value::Array>(structures.data);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (conflicts[i].empty()) continue;
        for (auto& [key, value] : std::get<Value::Object>(rows[i].data)) {
            if (key == "x") value = DecI64(buildings[i].x);
            if (key == "z") value = DecI64(buildings[i].z);
        }
    }
    return true;
}

bool Build(const HostedWorldSession& initial, const Value& structures, Value::Array& edits, std::string& error) {
    const auto* list = ReadStructures(initial, structures, error);
    if (!list || list->empty()) return list != nullptr;
    Site site(initial);
    for (const auto& edit : edits) {
        std::string kind;
        std::int64_t x{}, y{}, z{};
        if (ReadString(edit, "kind", kind) && kind == "cell" && sub_detail::ReadI64Json(edit, "x", x) &&
            sub_detail::ReadI64Json(edit, "y", y) && sub_detail::ReadI64Json(edit, "z", z))
            site.reserved.insert({x, y, z});
    }
    Layout layout;
    for (std::size_t i = 0; i < list->size(); ++i) {
        Building building;
        if (!building.Read((*list)[i], site.projection.Catalog(), error) || !site.Plan(building, layout, error)) {
            error = "第 " + std::to_string(i + 1) + " 座建筑，" + error;
            return false;
        }
    }
    Value::Array batch;
    batch.reserve(layout.blocks.size());
    for (const auto& [point, material] : layout.blocks)
        batch.emplace_back(Value::Object{{"kind", Value("cell")}, {"x", DecI64(point[0])}, {"y", DecI64(point[1])},
                                        {"z", DecI64(point[2])}, {"cell_id", DecI64(material)}});
    edits.insert(edits.end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
    return true;
}

} // namespace worldloom::apps::construction::authoring_building
