#include "studio/imports.hpp"
#include "models/construction.hpp"
#include "authoring_spatial.hpp"

#include <worldloom/narrative/class_operation.hpp>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace worldloom::apps::construction::map_edits {
namespace {

using core::Value;
using package::construction::GenericSpatialProjectionAdapter;
using sub_detail::DecI64;
using sub_detail::DecU64;

const GenericSpatialProjectionAdapter* Projection(const HostedWorldSession& session) {
    if (!View(session).definition_session || !package::construction::Context(View(session).generic_shared) || !View(session).projection ||
        View(session).projection != package::construction::Context(View(session).generic_shared)->grid ||
        View(session).definition_session->ProjectionAdapter() != View(session).projection) return nullptr;
    const auto* projection = package::construction::Context(View(session).generic_shared)->grid.get();
    return projection->Dimensions() == 2 || projection->Dimensions() == 3 ? projection : nullptr;
}

struct Axis {
    int first, last;

    int Read(const Value& view, std::string_view key, int fallback) const {
        std::int64_t n = 0;
        if (!sub_detail::ReadI64Json(view, key, n)) n = fallback;
        return static_cast<int>(std::clamp<std::int64_t>(n, first, last));
    }

    int Origin(int center, int size) const {
        return std::clamp(center - size / 2, first, last - size + 1);
    }
};

struct Bounds {
    Axis x, y, z;
};

Bounds WorldBounds(const GenericSpatialProjectionAdapter& projection) {
    const auto& generator = projection.Generator();
    if (!generator.Is3D()) return {{0, generator.Width() - 1}, {0, generator.Height() - 1}, {0, 0}};
    // Keep the light rule's 15-cell propagation plus its neighbour read inside the partition ID range.
    const auto horizontal = [](int span) -> Axis {
        return {driver::kMinSpatialPartitionCoord * span + 16, (driver::kMaxSpatialPartitionCoord + 1) * span - 17};
    };
    const auto [sx, sy, sz] = projection.PartitionSize();
    return {horizontal(sx), {0, sy - 1}, horizontal(sz)};
}

struct Cell {
    core::u32 material, wall, fluid, signal;
};

Cell ReadCell(const GenericSpatialProjectionAdapter& projection, int x, int y, int z) {
    const auto& field = projection.Field();
    const auto [coord, lx, ly, lz, index] = field.Locate(x, y, z);
    if (const auto* part = field.FindPartition(coord)) {
        const auto& layers = part->layers;
        // Lighting is derived from neighbours. Keep the wire and signal bits in the comparison.
        return {layers[0].Get(index), layers[1].Get(index), layers[2].Get(index),
                driver::NormalizePackageSignalLight(layers[3].Get(index)) >> 16};
    }
    const auto sample = projection.Generator().SampleAt(x, y, z);
    return {sample.fg_cell, sample.wall, driver::PackFluidCell(sample.fluid_type, sample.fluid_level), 0};
}

void ReadColumn(const GenericSpatialProjectionAdapter& projection, int x, int z,
                std::span<core::u32> values, driver::SpatialPartitionRecord& scratch) {
    const auto& field = projection.Field();
    const auto [coord, lx, ly, lz, index] = field.Locate(x, 0, z);
    if (const auto* part = field.FindPartition(coord)) {
        std::size_t offset = index;
        for (auto& material : values) {
            material = part->layers[0].Get(offset);
            offset += static_cast<std::size_t>(field.PartitionSizeX());
        }
        return;
    }
    // A one-column partition lets the generator share its terrain calculations across
    // the requested heights, without loading any new partitions into the live projection.
    for (auto& layer : scratch.layers) layer.Init(values.size());
    projection.Generator().PopulatePartition({x, 0, z}, scratch, 1, static_cast<int>(values.size()), 1);
    for (std::size_t i = 0; i < values.size(); ++i) values[i] = scratch.layers[0].Get(i);
}

Value MaterialRuns(std::span<const core::u32> values, int floor_y) {
    Value::Array runs;
    for (std::size_t start = static_cast<std::size_t>(floor_y); start < values.size();) {
        const auto material = values[start];
        std::size_t end = start + 1;
        while (end < values.size() && values[end] == material) ++end;
        if (material) {
            runs.push_back(DecU64(start));
            runs.push_back(DecU64(end - 1));
            runs.push_back(DecU64(material));
        }
        start = end;
    }
    return Value(std::move(runs));
}

template<class T>
const T* Field(const kernel::EntityState& row, core::u32 id) {
    const auto it = row.fields.find(id);
    return it == row.fields.end() ? nullptr : std::get_if<T>(&it->second.StorageValue());
}

bool InspectFixture(const kernel::WorldSnapshot& snapshot, kernel::PersistentIdentity authority,
                    int x, int y, int z, Value::Array& condition, std::string& error,
                    const kernel::WorldCheckpoint* draft_base) {
    using namespace package::construction::GenericWorldFields;
    using namespace package::construction::GenericWorldRelations;
    kernel::PersistentIdentity fixture{};
    bool new_fixture = false;
    const auto append_fields = [&](const auto& fields) {
        for (const auto& [key, value] : fields) {
            const auto* real = std::get_if<core::f64>(&value.StorageValue());
            condition.emplace_back(Value::Array{DecU64(key), DecU64(static_cast<core::u64>(value.Kind())),
                real ? DecU64(std::bit_cast<core::u64>(*real)) : sub_detail::PropToJson(value)});
        }
    };
    for (const auto& [id, row] : snapshot.entities) {
        const auto* tag = Field<std::string>(row, kClassTag);
        if (!tag || (*tag != "block_entity" && *tag != "station" && *tag != "signal_node")) continue;
        if (const auto* alive = Field<bool>(row, kAlive); alive && !*alive) continue;
        const auto number = [&](core::u32 key) -> core::i64 {
            const auto* v = Field<core::i64>(row, key);
            return v ? *v : 0;
        };
        if (number(kCellX) != x || number(kCellY) != y || number(kCellZ) != z) continue;
        if (fixture.IsValid() || number(kOwnerEntity) || number(kActiveLongActionId) ||
            number(kSmeltProgress) || number(kFuelTicks)) {
            error = "请先处理该格设施的归属或未完成的工作";
            return false;
        }
        fixture = id;
        // A new fixture occupies one explicit cell. Unrelated creations in the source can
        // shift its allocated IDs, but the coordinates, fields and links must still match.
        new_fixture = draft_base && draft_base->address == snapshot.address &&
                      row.born.address == snapshot.address && row.born.revision > draft_base->revision &&
                      !draft_base->entities.contains(id);
        condition.push_back(new_fixture ? Value("draft_fixture") : DecU64(id.value));
        append_fields(row.fields);
    }
    if (!fixture.IsValid() || !snapshot.relations.Get()) return true;
    for (const auto& [id, fact] : snapshot.relations.Get()->facts) {
        if (fact.closed) continue;
        bool touches = false, source = false, destination = false;
        for (const auto& endpoint : fact.spec.endpoints) {
            if (endpoint.entity == fixture) touches = true;
            if (endpoint.role_id == kRoleSrc && endpoint.entity == fixture) source = true;
            if (endpoint.role_id == kRoleDst && endpoint.entity == authority) destination = true;
        }
        if (!touches) continue;
        // Mining a container normally transfers its contents to the actor. An author edit
        // must never collect a player's inventory or detach a linked device.
        if (fact.spec.type != kRelAnchoredTo || !source || !destination || fact.spec.endpoints.size() != 2) {
            error = "请先清空容器并解除该格设施的归属或连接";
            return false;
        }
        if (new_fixture && draft_base && draft_base->relations.Get() &&
            !draft_base->relations.Get()->facts.contains(id) && fact.created.address == snapshot.address &&
            fact.created.revision > draft_base->revision &&
            fact.created.rule_id == package::construction::GenericWorldRuleIds::kSpatialEdit && !fact.spec.planned_end) {
            condition.emplace_back("draft_anchor");
            condition.push_back(DecU64(authority.value));
            append_fields(fact.spec.attributes);
        } else {
            condition.push_back(DecU64(id.value));
        }
    }
    return true;
}

} // namespace

Value SpatialView(const HostedWorldSession& session, const Value& view) {
    const auto* projection = Projection(session);
    if (!projection) return {};
    const auto bounds = WorldBounds(*projection);
    const auto& generator = projection->Generator();
    const bool is3d = generator.Is3D();
    const auto& vertical = is3d ? bounds.z : bounds.y;
    const int width = Axis{1, (std::min)(41, bounds.x.last - bounds.x.first + 1)}.Read(view, "width", 31);
    const int height = Axis{1, (std::min)(31, vertical.last - vertical.first + 1)}.Read(view, "height", 21);
    const int x = bounds.x.Read(view, "x", is3d ? 0 : generator.Width() / 2);
    const int z = bounds.z.Read(view, "z", 0);
    int y = bounds.y.Read(view, "y", is3d ? 0 : generator.SurfaceY2D(x));
    const int left = bounds.x.Origin(x, width);
    const int top = vertical.Origin(is3d ? z : y, height);
    const auto count = static_cast<std::size_t>(width * height);
    const int ceiling = is3d ? bounds.y.Read(view, "ceiling", bounds.y.last) : 0;
    const auto stride = static_cast<std::size_t>(ceiling + 1);
    int lowest = ceiling;
    std::vector<core::u32> samples(is3d ? count * stride : 0);
    driver::SpatialPartitionRecord scratch;
    Value::Array cells, heights, sides, materials;
    cells.reserve(count);
    if (is3d) {
        heights.reserve(count);
        sides.reserve(count);
    }
    for (int row = top; row < top + height; ++row) {
        for (int column = left; column < left + width; ++column) {
            if (!is3d) {
                cells.push_back(DecU64(ReadCell(*projection, column, row, 0).material));
                continue;
            }
            const auto values = std::span(samples).subspan(cells.size() * stride, stride);
            ReadColumn(*projection, column, row, values, scratch);
            int surface = ceiling;
            while (surface >= 0 && !values[static_cast<std::size_t>(surface)]) --surface;
            lowest = (std::min)(lowest, surface);
            if (column == x && row == z && !core::Member(view, "y")) y = (std::max)(0, surface);
            cells.push_back(DecU64(surface >= 0 ? values[static_cast<std::size_t>(surface)] : 0));
            heights.push_back(DecI64(surface));
            sides.push_back(DecU64(surface > 0 ? values[static_cast<std::size_t>(surface - 1)] : 0));
        }
    }
    const auto* textures=core::Member(projection->Catalog().hud_schema,"textures");
    const auto* finishes=textures?core::Member(*textures,"cells"):nullptr;
    for (const auto& cell : projection->Catalog().cells) {
        const auto* finish=finishes?core::Member(*finishes,std::to_string(cell.id)):nullptr;
        materials.emplace_back(Value::Object{{"id", DecU64(cell.id)}, {"key", Value(cell.key)},
            {"name", Value(cell.name)}, {"texture",finish?*finish:Value("")}, {"color", Value(cell.color_hex)}, {"solid", Value(cell.solid)}});
    }
    Value::Object result{
        {"dimensions", DecI64(projection->Dimensions())}, {"width", DecI64(width)}, {"height", DecI64(height)},
        {"x", DecI64(x)}, {"y", DecI64(y)}, {"z", DecI64(z)}, {"origin_x", DecI64(left)},
        {"origin_y", DecI64(is3d ? 0 : top)}, {"origin_z", DecI64(is3d ? top : 0)},
        {"min_x", DecI64(bounds.x.first)}, {"max_x", DecI64(bounds.x.last)},
        {"min_y", DecI64(bounds.y.first)}, {"max_y", DecI64(bounds.y.last)},
        {"min_z", DecI64(bounds.z.first)}, {"max_z", DecI64(bounds.z.last)}};
    result.emplace_back("cells", Value(std::move(cells)));
    result.emplace_back("heights", Value(std::move(heights)));
    result.emplace_back("side_cells", Value(std::move(sides)));
    if (is3d) {
        const int floor_y = (std::max)(0, lowest - 2);
        Value::Array columns;
        columns.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            columns.push_back(MaterialRuns(std::span(samples).subspan(i * stride, stride), floor_y));
        result.emplace_back("ceiling", DecI64(ceiling));
        result.emplace_back("floor_y", DecI64(floor_y));
        result.emplace_back("columns", Value(std::move(columns)));
    }
    result.emplace_back("materials", Value(std::move(materials)));
    return Value(std::move(result));
}

bool ApplyCell(HostedWorldSession& isolated, const Value& edit, Value& precondition, std::string& error,
               const kernel::WorldCheckpoint* draft_base) {
    error.clear();
    const auto* projection = Projection(isolated);
    if (!projection) {
        error = "该世界没有可编辑的方块投影";
        return false;
    }
    const auto bounds = WorldBounds(*projection);
    const auto read = [&](std::string_view key, Axis range, int& out) {
        std::int64_t value = 0;
        if (!sub_detail::ReadI64Json(edit, key, value) || value < range.first || value > range.last) return false;
        out = static_cast<int>(value);
        return true;
    };
    int x, y, z, material;
    std::string kind;
    if (!core::common_detail::ReadString(edit, "kind", kind) || kind != "cell" ||
        !read("x", bounds.x, x) || !read("y", bounds.y, y) || !read("z", bounds.z, z) ||
        !read("cell_id", {0, (std::numeric_limits<std::uint16_t>::max)()}, material) ||
        (material != 0 && !projection->Catalog().FindCell(static_cast<std::uint16_t>(material)))) {
        error = "请指定有效的方块坐标和材料编号";
        return false;
    }
    auto& session = *View(isolated).definition_session;
    const auto& runtime = session.Runtime();
    const auto before = runtime.FilteredSnapshot(View(isolated).SnapshotFilter());
    View(isolated).projection->SyncFromSnapshot(before);
    const auto cell = ReadCell(*projection, x, y, z);
    const kernel::PersistentIdentity authority{session.WorldDefinition().authority};
    Value::Array fields{DecI64(x), DecI64(y), DecI64(z), DecU64(cell.material), DecU64(cell.wall),
                        DecU64(cell.fluid), DecU64(cell.signal)};
    const bool replay = !std::holds_alternative<std::monostate>(precondition.data);
    if (!InspectFixture(before, authority, x, y, z, fields, error, draft_base)) {
        if (replay) error = "conflict: " + error;
        return false;
    }
    Value current(std::move(fields));
    if (replay && current != precondition) {
        error = "conflict: 目标格的材料、线路或设施已改变";
        return false;
    }
    kernel::ActionRequest request;
    request.address = before.address;
    request.actor = authority;
    request.rule_id = package::construction::GenericWorldRuleIds::kSpatialEdit;
    request.expected_revision = before.revision;
    const Value payload(Value::Object{{"op", Value(material == 0 ? "mine" : "place")},
        {"x", DecI64(x)}, {"y", DecI64(y)}, {"z", DecI64(z)}, {"cell_id", DecI64(material)}});
    std::string json;
    if (core::SerializeCanonicalJson(payload, json) != core::JsonError::NONE ||
        narrative::EncodeOperationParameters(Value(Value::Object{{"payload", Value(std::move(json))}}),
                                             request.parameters) != core::ValueError::NONE) {
        error = "无法编码方块编辑操作";
        return false;
    }
    std::shared_ptr<const kernel::ActionReceipt> receipt;
    const auto code = session.SubmitAction(request, &receipt, &error);
    if (code != core::ErrorCode::SUCCESS || !receipt || !receipt->Succeeded() ||
        receipt->state != kernel::ActionState::COMPLETED) {
        if (error.empty() && receipt) error = receipt->reason;
        if (error.empty()) error = "世界规则未接受方块编辑";
        if (replay || code == core::ErrorCode::ERR_WORLD_STALE_REVISION) error = "conflict: " + error;
        return false;
    }
    View(isolated).projection->SyncFromSnapshot(runtime.FilteredSnapshot(View(isolated).SnapshotFilter()));
    if (ReadCell(*projection, x, y, z).material != static_cast<core::u32>(material)) {
        error = "提交后的方块与指定材料不一致";
        return false;
    }
    if (!replay) precondition = std::move(current);
    return true;
}

} // namespace worldloom::apps::construction::map_edits
