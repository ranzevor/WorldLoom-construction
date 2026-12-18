#include "construction.hpp"
#include <worldloom/package/package_model.hpp>
#include <worldloom/core/json.hpp>
#include <worldloom/core/sha256.hpp>
#include <worldloom/driver/boids_flocking.hpp>
#include <worldloom/driver/cellular_wildfire.hpp>
#include <worldloom/driver/hydrology_swe.hpp>
#include <worldloom/driver/minkowski_ccd.hpp>
#include <worldloom/driver/navmesh_pathfinder.hpp>
#include <worldloom/driver/patch_compaction.hpp>
#include <worldloom/kernel/state_derivation.hpp>
#include "residents.hpp"
#include "dynamics.hpp"
#include <worldloom/narrative/episodic_memory_store.hpp>
#include <worldloom/narrative/epistemic_belief_graph.hpp>
#include <worldloom/sensory/acoustic_decay.hpp>
#include <worldloom/sensory/raycast_los.hpp>
#include <worldloom/sensory/vision_frustum.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <queue>
#include <set>
#include <sstream>

namespace worldloom::package::construction {
using namespace package_model;

const kernel::SnapshotEntityFilter& InactiveProjectileFilter() {
    static const kernel::SnapshotEntityFilter filter{{
        {GenericWorldFields::kClassTag, kernel::PropertyValue("projectile")},
        {GenericWorldFields::kAlive, kernel::PropertyValue(false)}
    }};
    return filter;
}

namespace {

using namespace GenericWorldFields;
using namespace GenericWorldRelations;
using namespace GenericWorldRuleIds;

void ConfigureSimulationSnapshot(kernel::RuleDefinition& rule, const std::shared_ptr<GenericWorldSharedState>& shared) {
    rule.entity_filter = InactiveProjectileFilter();
    rule.can_filter_entities = [shared] { return shared && shared->capability_router.ReadsOnlyActiveEntities(); };
}

[[nodiscard]] std::string ReadS(const core::Value& obj, std::string_view key, std::string def = {}) {
    const auto* m = core::Member(obj, key);
    if (m && std::holds_alternative<std::string>(m->data)) return std::get<std::string>(m->data);
    return def;
}

[[nodiscard]] bool ReadB(const core::Value& obj, std::string_view key, bool def = false) {
    const auto* m = core::Member(obj, key);
    if (m && std::holds_alternative<bool>(m->data)) return std::get<bool>(m->data);
    return def;
}

[[nodiscard]] std::int64_t ReadI(const core::Value& obj, std::string_view key, std::int64_t def = 0) {
    const auto* m = core::Member(obj, key);
    if (!m) return def;
    std::int64_t result;
    if (const auto* s = std::get_if<std::string>(&m->data); s && core::ParseJsonInteger(*s, result)) return result;
    if (const auto* d = std::get_if<core::Decimal>(&m->data); d && core::ParseJsonInteger(d->text, result)) return result;
    return def;
}

[[nodiscard]] double ReadR(const core::Value& obj, std::string_view key, double def = 0.0) {
    const auto* m = core::Member(obj, key);
    if (!m) return def;
    if (const auto* d = std::get_if<core::Decimal>(&m->data)) {
        double out = def;
        const auto r = std::from_chars(d->text.data(), d->text.data() + d->text.size(), out, std::chars_format::general);
        return (r.ec == std::errc{} && std::isfinite(out)) ? out : def;
    }
    if (const auto* s = std::get_if<std::string>(&m->data)) {
        double out = def;
        const auto r = std::from_chars(s->data(), s->data() + s->size(), out, std::chars_format::general);
        return (r.ec == std::errc{} && std::isfinite(out)) ? out : def;
    }
    return def;
}

[[nodiscard]] const kernel::PropertyValue* FindSnapshotField(
        const kernel::WorldSnapshot& snap, kernel::PersistentIdentity id, std::uint32_t fid) noexcept {
    const auto entity = snap.entities.find(id);
    if (entity == snap.entities.end()) return nullptr;
    const auto field = entity->second.fields.find(fid);
    return field == entity->second.fields.end() ? nullptr : &field->second;
}

[[nodiscard]] std::int64_t FieldI(const kernel::WorldSnapshot& snap, kernel::PersistentIdentity id, std::uint32_t fid, std::int64_t def = 0) noexcept {
    const auto* v = FindSnapshotField(snap, id, fid);
    if (!v) return def;
    if (const auto* i = std::get_if<core::i64>(&v->StorageValue())) return *i;
    if (const auto* u = std::get_if<core::u64>(&v->StorageValue())) return static_cast<std::int64_t>(*u);
    return def;
}

[[nodiscard]] double FieldR(const kernel::WorldSnapshot& snap, kernel::PersistentIdentity id, std::uint32_t fid, double def = 0.0) noexcept {
    const auto* v = FindSnapshotField(snap, id, fid);
    if (!v) return def;
    if (const auto* d = std::get_if<core::f64>(&v->StorageValue())) return *d;
    if (const auto* i = std::get_if<core::i64>(&v->StorageValue())) return static_cast<double>(*i);
    return def;
}

[[nodiscard]] bool FieldB(const kernel::WorldSnapshot& snap, kernel::PersistentIdentity id, std::uint32_t fid, bool def = false) noexcept {
    const auto* v = FindSnapshotField(snap, id, fid);
    if (!v) return def;
    if (const auto* b = std::get_if<bool>(&v->StorageValue())) return *b;
    return def;
}

[[nodiscard]] std::string FieldS(const kernel::WorldSnapshot& snap, kernel::PersistentIdentity id, std::uint32_t fid, std::string def = {}) {
    const auto* v = FindSnapshotField(snap, id, fid);
    if (!v) return def;
    if (const auto* s = std::get_if<std::string>(&v->StorageValue())) return *s;
    return def;
}

[[nodiscard]] resident::Observation ObserveResident(const kernel::WorldSnapshot& snap,kernel::PersistentIdentity who) {
    return {static_cast<core::i64>(snap.time),FieldI(snap,who,kTrustScore),FieldR(snap,who,kHp),
            FieldR(snap,{10},kDayTime),FieldB(snap,who,kHomeValid),FieldB(snap,{10},kAwakenedMode),
            FieldS(snap,{10},kWeather)};
}

[[nodiscard]] kernel::PersistentIdentity NextFreeEntityId(const kernel::ActionSnapshot& snap, std::uint64_t base = 1000) noexcept {
    return kernel::PersistentIdentity{snap.next_identity ? (std::max)(base, snap.next_identity) : 0};
}

[[nodiscard]] kernel::PersistentIdentity FindEntityByClassAndName(
    const kernel::WorldSnapshot& snap, std::string_view cls, std::string_view name
) {
    for (const auto& [eid, est] : snap.entities) {
        (void)est;
        if (FieldS(snap, eid, kClassTag) == cls && FieldS(snap, eid, kName) == name) return eid;
    }
    return {};
}

[[nodiscard]] kernel::PersistentIdentity FindChunkEntity(
    const kernel::WorldSnapshot& snap, std::int32_t cx, std::int32_t cy, std::int32_t cz
) {
    for (const auto& [eid, est] : snap.entities) {
        (void)est;
        if (FieldS(snap, eid, kClassTag) != "chunk") continue;
        if (FieldI(snap, eid, kChunkCx) == cx && FieldI(snap, eid, kChunkCy) == cy && FieldI(snap, eid, kChunkCz) == cz) {
            return eid;
        }
    }
    return {};
}

[[nodiscard]] kernel::PersistentIdentity FindAnchoredEntity(
    const kernel::WorldSnapshot& snap, std::int32_t x, std::int32_t y, std::int32_t z
) {
    for (const auto& [eid, est] : snap.entities) {
        (void)est;
        if (!FieldB(snap, eid, kAlive, true)) continue;
        const std::string tag = FieldS(snap, eid, kClassTag);
        if (tag != "block_entity" && tag != "station" && tag != "signal_node") continue;
        if (FieldI(snap, eid, kCellX) == x && FieldI(snap, eid, kCellY) == y && FieldI(snap, eid, kCellZ) == z) {
            return eid;
        }
    }
    return {};
}

[[nodiscard]] kernel::PersistentIdentity ResolveBlockContainer(const kernel::WorldSnapshot& snap,
        const core::Value& params, kernel::PersistentIdentity actor, bool is_3d, bool smelting) {
    const auto id = ReadI(params, "container_id", 0);
    const bool explicit_cell = core::Member(params, "x") && core::Member(params, "y");
    const auto acceptable = [&](kernel::PersistentIdentity entity) {
        if (!entity.IsValid() || !FieldB(snap, entity, kAlive, false) || FieldS(snap, entity, kClassTag) != "block_entity") return false;
        const auto kind = FieldS(snap, entity, kSubKind);
        return kind == "furnace" || (!smelting && kind == "chest");
    };
    const auto distance_squared = [&](kernel::PersistentIdentity entity) {
        const double dx = static_cast<double>(FieldI(snap, entity, kCellX)) + 0.5 - FieldR(snap, actor, kPosX);
        const double dy = static_cast<double>(FieldI(snap, entity, kCellY)) + 0.5 - FieldR(snap, actor, kPosY);
        const double dz = is_3d ? static_cast<double>(FieldI(snap, entity, kCellZ)) + 0.5 - FieldR(snap, actor, kPosZ) : 0.0;
        return dx * dx + dy * dy + dz * dz;
    };
    double limit = smelting ? 144.0 : 100.0;
    if (id != 0 || explicit_cell) {
        const auto target = id != 0 ? kernel::PersistentIdentity{static_cast<core::u64>(id)}
            : FindAnchoredEntity(snap, static_cast<std::int32_t>(ReadI(params, "x")), static_cast<std::int32_t>(ReadI(params, "y")),
                                 is_3d ? static_cast<std::int32_t>(ReadI(params, "z")) : 0);
        if (acceptable(target) && (actor.value == 10 || FieldS(snap, actor, kGameMode) == "creative" || distance_squared(target) <= limit)) return target;
        return {};
    }
    kernel::PersistentIdentity nearest{};
    if (smelting) {
        for (const auto& [entity, _] : snap.entities) {
            if (!acceptable(entity)) continue;
            const double distance = distance_squared(entity);
            if (distance <= limit) { limit = distance; nearest = entity; }
        }
    }
    return nearest;
}

struct HeldItemRef {
    kernel::PersistentIdentity item_entity{};
    kernel::RelationIdentity rel_id{};
    std::int64_t slot{0};
    std::uint16_t item_id{0};
    std::int64_t count{0};
    std::int64_t durability{0};
    std::string prefix{};
};

[[nodiscard]] std::vector<HeldItemRef> ListContainerItems(
    const kernel::WorldSnapshot& snap,
    kernel::PersistentIdentity holder,
    kernel::RelationTypeKey rel_type = kRelContains
) {
    std::vector<HeldItemRef> out;
    if (!snap.relations.IsPresent() || snap.relations.Get() == nullptr) return out;
    for (const auto& [rid, fact] : snap.relations.Get()->facts) {
        if (fact.IsCancelled() || fact.closed.has_value() || fact.spec.type != rel_type) continue;
        kernel::PersistentIdentity src{}, dst{};
        for (const auto& ep : fact.spec.endpoints) {
            if (ep.role_id == kRoleSrc) src = ep.entity;
            else if (ep.role_id == kRoleDst) dst = ep.entity;
        }
        if (src != holder || !dst.IsValid() || !FieldB(snap, dst, kAlive, true)) continue;
        HeldItemRef ref;
        ref.item_entity = dst;
        ref.rel_id = rid;
        if (const auto ait = fact.spec.attributes.find(1u); ait != fact.spec.attributes.end()) {
            if (const auto* si = std::get_if<core::i64>(&ait->second.StorageValue())) ref.slot = *si;
        }
        ref.item_id = static_cast<std::uint16_t>(FieldI(snap, dst, kItemId, 0));
        ref.count = FieldI(snap, dst, kItemCount, 0);
        ref.durability = FieldI(snap, dst, kItemDurability, 0);
        ref.prefix = FieldS(snap, dst, kItemPrefix);
        if (ref.item_id != 0 && ref.count > 0) out.push_back(std::move(ref));
    }
    std::sort(out.begin(), out.end(), [](const HeldItemRef& a, const HeldItemRef& b) {
        return std::tie(a.slot, a.rel_id) < std::tie(b.slot, b.rel_id);
    });
    return out;
}

void PushCompleteEntityCreation(const GenericContentCatalog& catalog, kernel::ActionEvaluation& ev, kernel::EntityCreation create) {
    static const auto kBindings = BuildGenericWorldFieldBindings();
    const auto& tag = std::get<std::string>(create.fields.at(kClassTag).StorageValue());
    const auto selected = catalog.entity_components.find(tag);
    for (const auto& b : kBindings) {
        if (selected != catalog.entity_components.end() && !selected->second.contains(b.key.first)) continue;
        if (!create.fields.contains(b.field_id)) {
            if (b.kind == kernel::PropertyValueKind::BOOLEAN) {
                create.fields[b.field_id] = kernel::PropertyValue(false);
            } else if (b.kind == kernel::PropertyValueKind::TEXT) {
                create.fields[b.field_id] = kernel::PropertyValue(std::string{});
            } else if (b.kind == kernel::PropertyValueKind::REAL) {
                create.fields[b.field_id] = kernel::PropertyValue(0.0);
            } else {
                create.fields[b.field_id] = kernel::PropertyValue(core::i64{0});
            }
        }
    }
    ev.created_entities.push_back(std::move(create));
}

kernel::PersistentIdentity CreateBlockEntity(const kernel::WorldSnapshot& snap, const GenericContentCatalog& cat, const GenericCellDef& cell,
        std::int32_t cx_cell, std::int32_t cy_cell, std::int32_t cz_cell,
        kernel::PersistentIdentity& alloc_id, kernel::ActionEvaluation& ev) {
    const kernel::PersistentIdentity bpid = alloc_id;
    alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
    kernel::EntityCreation create;
    create.identity = bpid;
    create.fields[kClassTag] = kernel::PropertyValue(std::string("block_entity"));
    create.fields[kAlive] = kernel::PropertyValue(true);
    create.fields[kName] = kernel::PropertyValue(cell.name);
    create.fields[kSubKind] = kernel::PropertyValue(cell.block_entity_kind);
    create.fields[kCellX] = kernel::PropertyValue(static_cast<core::i64>(cx_cell));
    create.fields[kCellY] = kernel::PropertyValue(static_cast<core::i64>(cy_cell));
    create.fields[kCellZ] = kernel::PropertyValue(static_cast<core::i64>(cz_cell));
    create.fields[kMaxSlots] = kernel::PropertyValue(core::i64{27});
    if (cell.block_entity_kind == "timer") {
        create.fields[kSignalTimerPeriod] = kernel::PropertyValue(core::i64{10});
    }
    PushCompleteEntityCreation(cat, ev, std::move(create));
    kernel::RelationFactSpec rspec;
    rspec.type = kRelAnchoredTo;
    rspec.endpoints = {{kRoleSrc, bpid}, {kRoleDst, kernel::PersistentIdentity{10}}};
    rspec.attributes[1u] = kernel::PropertyValue(static_cast<core::i64>(cx_cell));
    rspec.attributes[2u] = kernel::PropertyValue(static_cast<core::i64>(cy_cell));
    rspec.attributes[3u] = kernel::PropertyValue(static_cast<core::i64>(cz_cell));
    rspec.begin = snap.time;
    ev.relation_effects.push_back({kernel::RelationEffectKind::CREATE, {}, std::move(rspec)});
    return bpid;
}

void AppendItemToContainer(
    const kernel::WorldSnapshot& snap,
    const GenericContentCatalog& cat,
    kernel::PersistentIdentity holder,
    std::uint16_t item_id,
    std::int64_t count,
    std::int32_t durability,
    const std::string& prefix,
    kernel::PersistentIdentity& alloc_id,
    kernel::ActionEvaluation& ev,
    kernel::RelationTypeKey rel_type = kRelContains,
    std::optional<std::int64_t> forced_slot = std::nullopt
) {
    if (item_id == 0 || count <= 0) return;
    const auto existing = ListContainerItems(snap, holder, rel_type);
    if (!forced_slot && durability == 0 && prefix.empty()) {
        for (const auto& it : existing) {
            if (it.item_id == item_id && it.durability == 0 && it.prefix.empty()) {
                ev.mutations.push_back({it.item_entity, kItemCount, kernel::MutationOp::SET,
                    kernel::PropertyValue(static_cast<core::i64>(it.count + count))});
                return;
            }
        }
    }
    std::set<std::int64_t> used_slots;
    for (const auto& it : existing) used_slots.insert(it.slot);
    std::int64_t slot = forced_slot.value_or(0);
    if (!forced_slot) {
        while (used_slots.contains(slot)) ++slot;
    }
    const auto* idef = cat.FindItem(item_id);
    const kernel::PersistentIdentity item_pid = alloc_id;
    alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
    kernel::EntityCreation create;
    create.identity = item_pid;
    create.fields[kClassTag] = kernel::PropertyValue(std::string("item_stack"));
    create.fields[kAlive] = kernel::PropertyValue(true);
    create.fields[kName] = kernel::PropertyValue(idef ? idef->name : ("item_" + std::to_string(item_id)));
    create.fields[kItemId] = kernel::PropertyValue(static_cast<core::i64>(item_id));
    create.fields[kItemCount] = kernel::PropertyValue(static_cast<core::i64>(count));
    create.fields[kItemDurability] = kernel::PropertyValue(static_cast<core::i64>(durability));
    create.fields[kItemPrefix] = kernel::PropertyValue(prefix);
    create.fields[kItemMeaning] = kernel::PropertyValue(idef ? idef->meaning : std::string{});
    PushCompleteEntityCreation(cat, ev, std::move(create));

    kernel::RelationFactSpec rspec;
    rspec.type = rel_type;
    rspec.endpoints = {{kRoleSrc, holder}, {kRoleDst, item_pid}};
    rspec.attributes[1u] = kernel::PropertyValue(static_cast<core::i64>(slot));
    rspec.begin = snap.time;
    ev.relation_effects.push_back({kernel::RelationEffectKind::CREATE, {}, std::move(rspec)});
}

// 100% pure transactional copy-on-write spatial partition staging.
// Evaluators NEVER mutate shared->grid->MutableField() before WorldRuntime commits!
class StagedSpatialEdits {
public:
    StagedSpatialEdits(
        const kernel::WorldSnapshot& snap,
        const GenericWorldSharedState& shared
    ) : snap_(snap), shared_(shared) {
        if (shared_.catalog && shared_.catalog->dimensions > 0) {
            sx_ = (std::max)(1, shared_.catalog->chunk_sx);
            sy_ = (std::max)(1, shared_.catalog->chunk_sy);
            sz_ = (shared_.catalog->dimensions == 3) ? (std::max)(1, shared_.catalog->chunk_sz) : 1;
            is_3d_ = (shared_.catalog->dimensions == 3);
        }
        // Index existing chunk entities from immutable snapshot for O(1) lookup
        for (const auto& [pid, est] : snap_.entities) {
            const auto tag_it = est.fields.find(kClassTag);
            if (tag_it == est.fields.end() || tag_it->second.Kind() != kernel::PropertyValueKind::TEXT) continue;
            if (std::get<std::string>(tag_it->second.StorageValue()) != "chunk") continue;
            const auto cx = static_cast<std::int32_t>(FieldI(snap_, pid, kChunkCx, 0));
            const auto cy = static_cast<std::int32_t>(FieldI(snap_, pid, kChunkCy, 0));
            const auto cz = static_cast<std::int32_t>(FieldI(snap_, pid, kChunkCz, 0));
            chunk_entities_[{cx, cy, cz}] = pid;
        }
    }

    [[nodiscard]] driver::SpatialPartitionCoord3D WorldToPartition(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept {
        auto fdiv = [](std::int32_t a, std::int32_t b) noexcept {
            const std::int32_t q = a / b;
            const std::int32_t r = a % b;
            return (r != 0 && ((r < 0) != (b < 0))) ? (q - 1) : q;
        };
        return {fdiv(x, sx_), fdiv(y, sy_), is_3d_ ? fdiv(z, sz_) : 0};
    }

    [[nodiscard]] std::size_t LocalIndex(std::int32_t x, std::int32_t y, std::int32_t z, driver::SpatialPartitionCoord3D coord) const noexcept {
        const auto lx = static_cast<std::size_t>(x - coord.cx * sx_);
        const auto ly = static_cast<std::size_t>(y - coord.cy * sy_);
        const auto lz = is_3d_ ? static_cast<std::size_t>(z - coord.cz * sz_) : 0u;
        return (lz * static_cast<std::size_t>(sy_) + ly) * static_cast<std::size_t>(sx_) + lx;
    }

    [[nodiscard]] std::uint32_t GetCell(std::int32_t x, std::int32_t y, std::int32_t z, driver::SpatialFieldLayer layer) {
        if (!is_3d_) z = 0;
        if (is_3d_ && (y < 0 || y >= sy_)) return 0;
        if (!is_3d_ && shared_.generator && (x < 0 || x >= shared_.generator->Width() || y < 0 || y >= shared_.generator->Height())) return 0;
        const auto coord = WorldToPartition(x, y, z);
        const auto key = std::make_tuple(coord.cx, coord.cy, coord.cz);
        const std::size_t idx = LocalIndex(x, y, z, coord);
        const std::size_t lidx = static_cast<std::size_t>(layer);
        if (auto it = staged_.find(key); it != staged_.end()) {
            return it->second.layers[lidx].Get(idx);
        }
        if (auto rit = read_cache_.find(key); rit != read_cache_.end()) {
            return rit->second.layers[lidx].Get(idx);
        }
        // Check snapshot chunk entity first (authoritative committed override)
        if (const auto cit = chunk_entities_.find(key); cit != chunk_entities_.end()) {
            auto& rec = LoadPartitionIntoCache(coord, cit->second);
            return rec.layers[lidx].Get(idx);
        }
        // Fallback to pure deterministic generator sample (zero allocation!)
        if (shared_.generator) {
            const auto smp = shared_.generator->SampleAt(x, y, z);
            if (layer == driver::SpatialFieldLayer::LAYER_0) return smp.fg_cell;
            if (layer == driver::SpatialFieldLayer::LAYER_1) return smp.wall;
            if (layer == driver::SpatialFieldLayer::LAYER_2) return driver::PackFluidCell(smp.fluid_type, smp.fluid_level);
            if (layer == driver::SpatialFieldLayer::LAYER_3) return driver::PackSignalLight(0, 0, shared_.generator->SampleLight(smp));
        }
        return 0;
    }

    void SetCell(std::int32_t x, std::int32_t y, std::int32_t z, driver::SpatialFieldLayer layer, std::uint32_t val) {
        if (!is_3d_) z = 0;
        if (is_3d_ && (y < 0 || y >= sy_)) return;
        if (!is_3d_ && shared_.generator && (x < 0 || x >= shared_.generator->Width() || y < 0 || y >= shared_.generator->Height())) return;
        const auto coord = WorldToPartition(x, y, z);
        if (GetCell(x, y, z, layer) == val) return;
        auto& rec = EnsureStaged(coord);
        const std::size_t idx = LocalIndex(x, y, z, coord);
        rec.layers[static_cast<std::size_t>(layer)].Set(idx, val);
    }

    using Position = std::array<std::int32_t, 3>;
    [[nodiscard]] static bool Neighbour(Position p, int direction, Position& out) noexcept {
        auto& axis = p[direction / 2];
        if (direction % 2 == 0) {
            if (axis == (std::numeric_limits<std::int32_t>::max)()) return false;
            ++axis;
        } else {
            if (axis == (std::numeric_limits<std::int32_t>::min)()) return false;
            --axis;
        }
        out = p;
        return true;
    }

    void UpdateBlockLight(std::int32_t ox, std::int32_t oy, std::int32_t oz, const GenericContentCatalog& cat) {
        // Four-bit light reaches at most 15 cells. Include one more for neighbour
        // reads and discard the cache after this single propagation.
        constexpr int reach = 15, halo = reach + 1, side = 2 * halo + 1;
        struct Sample {
            std::uint32_t light{};
            std::uint16_t emission{};
            bool loaded{}, queued{}, material_loaded{}, transparent{};
        };
        std::vector<Sample> samples(side * side * (is_3d_ ? side : 1));
        const auto sample = [&](Position p) -> Sample& {
            const int z = is_3d_ ? p[2] - oz + halo : 0;
            return samples[(z * side + (p[1] - oy + halo)) * side + (p[0] - ox + halo)];
        };
        const auto light_at = [&](Position p) {
            auto& s = sample(p);
            if (!s.loaded) {
                s.light = GetCell(p[0], p[1], p[2], driver::SpatialFieldLayer::LAYER_3);
                s.loaded = true;
            }
            return s.light;
        };
        std::vector<Position> pending;
        const auto enqueue = [&](Position p) {
            if ((!is_3d_ && (p[0] < 0 || p[0] >= shared_.generator->Width())) ||
                p[1] < 0 || p[1] >= (is_3d_ ? sy_ : shared_.generator->Height()) ||
                std::abs(p[0]-ox) + std::abs(p[1]-oy) + std::abs(p[2]-oz) > reach) return;
            auto& s = sample(p);
            if (!s.queued) {
                s.queued = true;
                pending.push_back(p);
            }
        };
        enqueue({ox, oy, oz});
        for (std::size_t head = 0; head < pending.size(); ++head) {
            const auto p = pending[head];
            auto& here = sample(p);
            here.queued = false;
            if (!here.material_loaded) {
                const auto fg = static_cast<std::uint16_t>(GetCell(p[0], p[1], p[2], driver::SpatialFieldLayer::LAYER_0));
                const auto* cell = cat.FindCell(fg);
                if (cell) here.emission = driver::PackBlockLight({cell->light_r, cell->light_g, cell->light_b});
                here.transparent = fg == 0 || (cell && cell->transparent);
                here.material_loaded = true;
            }
            auto rgb = driver::UnpackBlockLight(here.emission);
            const int directions = is_3d_ ? 6 : 4;
            Position neighbour;
            if (here.transparent) {
                for (int i = 0; i < directions; ++i) {
                    if (!Neighbour(p, i, neighbour)) continue;
                    const auto n = driver::UnpackBlockLight(light_at(neighbour));
                    for (std::size_t ch = 0; ch < rgb.size(); ++ch)
                        if (n[ch] > rgb[ch]) rgb[ch] = static_cast<std::uint8_t>(n[ch]-1);
                }
            }
            const auto original = light_at(p);
            const auto next = (driver::NormalizePackageSignalLight(original) & 0xffff0000u) | driver::PackBlockLight(rgb);
            const bool changed = driver::UnpackBlockLight(original) != rgb;
            if (changed) {
                SetCell(p[0], p[1], p[2], driver::SpatialFieldLayer::LAYER_3, next);
                here.light = next;
            }
            if (!changed && p != Position{ox, oy, oz}) continue;
            for (int i = 0; i < directions; ++i) {
                if (Neighbour(p, i, neighbour)) enqueue(neighbour);
            }
        }
    }

    void DetonateExplosion(
        std::int32_t ox, std::int32_t oy, std::int32_t oz,
        std::int32_t radius,
        const GenericContentCatalog& cat,
        kernel::ActionEvaluation& ev
    ) {
        if (!is_3d_) oz = 0;
        const std::int32_t r2 = radius * radius;
        for (std::int32_t dx = -radius; dx <= radius; ++dx) {
            for (std::int32_t dy = -radius; dy <= radius; ++dy) {
                for (std::int32_t dz = (is_3d_ ? -radius : 0); dz <= (is_3d_ ? radius : 0); ++dz) {
                    if (dx * dx + dy * dy + dz * dz > r2) continue;
                    const auto cid = static_cast<std::uint16_t>(GetCell(ox + dx, oy + dy, oz + dz, driver::SpatialFieldLayer::LAYER_0));
                    if (cid == 0) continue;
                    const auto* cdef = cat.FindCell(cid);
                    if (cdef && cdef->hardness >= 255) continue; // Respect unbreakable bedrock
                    SetCell(ox + dx, oy + dy, oz + dz, driver::SpatialFieldLayer::LAYER_0, 0);
                    SetCell(ox + dx, oy + dy, oz + dz, driver::SpatialFieldLayer::LAYER_3, 0);
                }
            }
        }
        // Apply blast damage to nearby living entities
        const double blast_r = static_cast<double>(radius) + 1.5;
        for (const auto& [eid, _] : snap_.entities) {
            if (!FieldB(snap_, eid, kAlive, true)) continue;
            const std::string tag = FieldS(snap_, eid, kClassTag);
            if (tag != "player" && tag != "mob" && tag != "boss" && tag != "npc" && tag != "fauna") continue;
            if (tag == "player" && FieldS(snap_, eid, kGameMode, "survival") != "survival") continue;
            const double ex = FieldR(snap_, eid, kPosX) - (static_cast<double>(ox) + 0.5);
            const double ey = FieldR(snap_, eid, kPosY) - (static_cast<double>(oy) + 0.5);
            const double ez = is_3d_ ? (FieldR(snap_, eid, kPosZ) - (static_cast<double>(oz) + 0.5)) : 0.0;
            const double dist = std::sqrt(ex * ex + ey * ey + ez * ez);
            if (dist <= blast_r) {
                const double falloff = 1.0 - (dist / (blast_r + 0.5));
                const double raw_dmg = (is_3d_ ? 14.0 : 45.0) * falloff;
                const double def = static_cast<double>(FieldI(snap_, eid, kDefense, 0));
                const double dmg = (std::max)(1.0, raw_dmg - def * 0.5);
                const double next_hp = (std::max)(0.0, FieldR(snap_, eid, kHp, 20.0) - dmg);
                ev.mutations.push_back({eid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(next_hp)});
                if (next_hp <= 0.0) {
                    ev.mutations.push_back({eid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                }
            }
        }
    }

    [[nodiscard]] const std::map<std::tuple<std::int32_t, std::int32_t, std::int32_t>, kernel::PersistentIdentity>& SnapshotChunks() const noexcept {
        return chunk_entities_;
    }

    const driver::SpatialPartitionRecord& SimulationPartition(driver::SpatialPartitionCoord3D coord, kernel::PersistentIdentity id) {
        const auto key = std::make_tuple(coord.cx, coord.cy, coord.cz);
        if (const auto it = staged_.find(key); it != staged_.end()) return it->second;
        if (const auto it = read_cache_.find(key); it != read_cache_.end()) return it->second;
        return LoadPartitionIntoCache(coord, id);
    }

    void EmitAll(kernel::PersistentIdentity& alloc_id, kernel::ActionEvaluation& ev) {
        for (auto& [key, rec] : staged_) {
            const auto [cx, cy, cz] = key;
            rec.coord = {cx, cy, cz};
            rec.revision = (std::max<core::u64>)(1u, rec.revision) + 1u;
            const std::string b64 = driver::EncodeSpatialPartitionBlobBase64(rec);
            if (const auto cit = chunk_entities_.find(key); cit != chunk_entities_.end()) {
                ev.mutations.push_back({cit->second, kChunkRev, kernel::MutationOp::SET,
                    kernel::PropertyValue(static_cast<core::i64>(rec.revision))});
                ev.mutations.push_back({cit->second, kChunkBlobB64, kernel::MutationOp::SET,
                    kernel::PropertyValue(b64)});
            } else {
                const kernel::PersistentIdentity npid = alloc_id;
                alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                kernel::EntityCreation create;
                create.identity = npid;
                create.fields[kClassTag] = kernel::PropertyValue(std::string("chunk"));
                create.fields[kAlive] = kernel::PropertyValue(true);
                create.fields[kName] = kernel::PropertyValue("chunk_" + std::to_string(cx) + "_" + std::to_string(cy) + "_" + std::to_string(cz));
                create.fields[kChunkCx] = kernel::PropertyValue(static_cast<core::i64>(cx));
                create.fields[kChunkCy] = kernel::PropertyValue(static_cast<core::i64>(cy));
                create.fields[kChunkCz] = kernel::PropertyValue(static_cast<core::i64>(cz));
                create.fields[kChunkRev] = kernel::PropertyValue(static_cast<core::i64>(rec.revision));
                create.fields[kChunkBlobB64] = kernel::PropertyValue(b64);
                PushCompleteEntityCreation(*shared_.catalog, ev, std::move(create));
            }
        }
    }

    [[nodiscard]] std::int32_t SizeX() const noexcept { return sx_; }
    [[nodiscard]] std::int32_t SizeY() const noexcept { return sy_; }
    [[nodiscard]] std::int32_t SizeZ() const noexcept { return sz_; }
    [[nodiscard]] bool Is3D() const noexcept { return is_3d_; }

private:
    driver::SpatialPartitionRecord& LoadPartitionIntoCache(driver::SpatialPartitionCoord3D coord, kernel::PersistentIdentity cid) {
        const auto key = std::make_tuple(coord.cx, coord.cy, coord.cz);
        const std::size_t cells_per = static_cast<std::size_t>(sx_) * static_cast<std::size_t>(sy_) * static_cast<std::size_t>(sz_);
        driver::SpatialPartitionRecord rec;
        rec.coord = coord;
        const auto& fields = snap_.entities.at(cid).fields;
        const auto blob = fields.find(kChunkBlobB64);
        const auto* encoded = blob == fields.end() ? nullptr : std::get_if<std::string>(&blob->second.StorageValue());
        const auto revision = FieldI(snap_, cid, kChunkRev, 1);
        if (encoded && !encoded->empty() &&
            ((shared_.grid && shared_.grid->CopySyncedPartition(coord, revision, *encoded, rec)) ||
             driver::DecodeSpatialPartitionBlobBase64(*encoded, cells_per, rec))) {
            rec.coord = coord;
            rec.revision = static_cast<core::u64>((std::max<std::int64_t>)(1, revision));
        } else {
            for (auto& layer : rec.layers) layer.Init(cells_per, 0);
            if (shared_.generator) shared_.generator->PopulatePartition(coord, rec, sx_, sy_, sz_);
            rec.revision = 1;
        }
        return read_cache_.emplace(key, std::move(rec)).first->second;
    }

    driver::SpatialPartitionRecord& EnsureStaged(driver::SpatialPartitionCoord3D coord) {
        const auto key = std::make_tuple(coord.cx, coord.cy, coord.cz);
        if (auto it = staged_.find(key); it != staged_.end()) return it->second;
        if (auto rit = read_cache_.find(key); rit != read_cache_.end()) {
            return staged_.insert(read_cache_.extract(rit)).position->second;
        }
        if (const auto cit = chunk_entities_.find(key); cit != chunk_entities_.end()) {
            LoadPartitionIntoCache(coord, cit->second);
            return staged_.insert(read_cache_.extract(key)).position->second;
        }
        const std::size_t cells_per = static_cast<std::size_t>(sx_) * static_cast<std::size_t>(sy_) * static_cast<std::size_t>(sz_);
        driver::SpatialPartitionRecord rec;
        rec.coord = coord;
        rec.revision = 1;
        for (auto& l : rec.layers) l.Init(cells_per, 0);
        if (shared_.generator) {
            shared_.generator->PopulatePartition(coord, rec, sx_, sy_, sz_);
        }
        return staged_.emplace(key, std::move(rec)).first->second;
    }

    const kernel::WorldSnapshot& snap_;
    const GenericWorldSharedState& shared_;
    std::int32_t sx_{16}, sy_{16}, sz_{1};
    bool is_3d_{false};
    std::map<std::tuple<std::int32_t, std::int32_t, std::int32_t>, kernel::PersistentIdentity> chunk_entities_;
    std::map<std::tuple<std::int32_t, std::int32_t, std::int32_t>, driver::SpatialPartitionRecord> read_cache_;
    std::map<std::tuple<std::int32_t, std::int32_t, std::int32_t>, driver::SpatialPartitionRecord> staged_;
};

void PulseCircuit(const kernel::WorldSnapshot& snap, const GenericContentCatalog& cat, StagedSpatialEdits& staged,
                  int x, int y, int z, unsigned channel, kernel::PersistentIdentity& alloc_id, kernel::ActionEvaluation& ev) {
    const auto channel_bit = 1u << channel;
    std::vector<std::tuple<int, int, int>> pads;
    // BFS across connected signal wires (either 3D wire_cell or 2D LAYER_3 RGB channel bit)
    std::queue<std::tuple<std::int32_t, std::int32_t, std::int32_t>> q;
    std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> seen;
    q.push({x, y, z});
    seen.insert({x, y, z});

    while (!q.empty()) {
        const auto [cx, cy, cz] = q.front();
        q.pop();
        const auto cell_id = static_cast<std::uint16_t>(staged.GetCell(cx, cy, cz, driver::SpatialFieldLayer::LAYER_0));
        const auto* cdef = cat.FindCell(cell_id);
        if (cdef) {
            if (cdef->block_entity_kind == "teleporter") pads.emplace_back(cx, cy, cz);
            if ((cat.tnt_cell != 0 && cell_id == cat.tnt_cell) || cdef->key == "tnt") {
                staged.DetonateExplosion(cx, cy, cz, 3, cat, ev);
                continue;
            }
            std::uint16_t next_id = 0;
            if (cell_id == cat.lamp_off_cell && cat.lamp_on_cell != 0) next_id = cat.lamp_on_cell;
            else if (cell_id == cat.lamp_on_cell && cat.lamp_off_cell != 0) next_id = cat.lamp_off_cell;
            else if (cdef->toggle_pair_id != 0) next_id = cdef->toggle_pair_id;
            else if (cat.actuator_solid_cell != 0 && cell_id == cat.actuator_solid_cell && cat.actuator_open_cell != 0) {
                next_id = cat.actuator_open_cell;
            } else if (cat.actuator_open_cell != 0 && cell_id == cat.actuator_open_cell && cat.actuator_solid_cell != 0) {
                next_id = cat.actuator_solid_cell;
            }
            if (next_id != 0) {
                staged.SetCell(cx, cy, cz, driver::SpatialFieldLayer::LAYER_0, next_id);
                staged.UpdateBlockLight(cx, cy, cz, cat);
            }
            if (cdef->block_entity_kind == "dart_trap") {
                const kernel::PersistentIdentity ppid = alloc_id;
                alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                kernel::EntityCreation proj;
                proj.identity = ppid;
                proj.fields[kClassTag] = kernel::PropertyValue(std::string("projectile"));
                proj.fields[kAlive] = kernel::PropertyValue(true);
                proj.fields[kName] = kernel::PropertyValue(std::string("dart"));
                proj.fields[kPosX] = kernel::PropertyValue(static_cast<double>(cx) + 1.0);
                proj.fields[kPosY] = kernel::PropertyValue(static_cast<double>(cy) + 0.5);
                proj.fields[kPosZ] = kernel::PropertyValue(static_cast<double>(cz) + 0.5);
                proj.fields[kVelX] = kernel::PropertyValue(10.0);
                proj.fields[kVelY] = kernel::PropertyValue(0.0);
                proj.fields[kVelZ] = kernel::PropertyValue(0.0);
                proj.fields[kContactDamage] = kernel::PropertyValue(15.0);
                proj.fields[kProjExpireTick] = kernel::PropertyValue(static_cast<core::i64>(snap.time + 60));
                PushCompleteEntityCreation(cat, ev, std::move(proj));
            }
        }
        const auto here_mask = driver::UnpackWireMask(driver::NormalizePackageSignalLight(staged.GetCell(cx, cy, cz, driver::SpatialFieldLayer::LAYER_3)));
        if (!(cx == x && cy == y && cz == z) && !(cat.wire_cell && cell_id == cat.wire_cell) &&
            !(cat.multi_channel_wires_enabled && (here_mask & channel_bit))) continue;
        const int ndirs = (cat.dimensions == 3) ? 6 : 4;
        for (int d = 0; d < ndirs; ++d) {
            StagedSpatialEdits::Position neighbour;
            if (!StagedSpatialEdits::Neighbour({cx, cy, cz}, d, neighbour)) continue;
            const auto [nx, ny, nz] = neighbour;
            if (seen.contains({nx, ny, nz})) continue;
            const auto ncell = static_cast<std::uint16_t>(staged.GetCell(nx, ny, nz, driver::SpatialFieldLayer::LAYER_0));
            const auto nl3 = staged.GetCell(nx, ny, nz, driver::SpatialFieldLayer::LAYER_3);
            const auto mask = driver::UnpackWireMask(driver::NormalizePackageSignalLight(nl3));
            if (cat.multi_channel_wires_enabled && mask && !(mask & channel_bit)) continue;
            const auto* ncd = cat.FindCell(ncell);
            const bool is_wire = (cat.wire_cell && ncell == cat.wire_cell) ||
                                 (cat.multi_channel_wires_enabled && (mask & channel_bit));
            const bool is_sink = ncell && ((ncell == cat.lamp_off_cell || ncell == cat.lamp_on_cell || ncell == cat.tnt_cell) ||
                (cat.actuator_open_cell && (ncell == cat.actuator_open_cell || ncell == cat.actuator_solid_cell)) ||
                (ncd && (ncd->toggle_pair_id || ncd->block_entity_kind == "teleporter" || ncd->block_entity_kind == "dart_trap")));
            if (is_wire || is_sink) {
                seen.insert({nx, ny, nz});
                q.push({nx, ny, nz});
            }
        }
    }
    if (pads.size() < 2) return;
    std::sort(pads.begin(), pads.end());
    for (const auto& [id, _] : snap.entities) {
        if (!FieldB(snap, id, kAlive) || FieldS(snap, id, kClassTag) != "player") continue;
        const double px = FieldR(snap, id, kPosX), py = FieldR(snap, id, kPosY);
        for (std::size_t i = 0; i < pads.size(); ++i) {
            const auto [ax, ay, az] = pads[i];
            if (std::abs(px - (ax + 0.5)) > 0.75 || std::abs(py - (ay + 0.5)) > 1.5 ||
                (cat.dimensions == 3 && std::abs(FieldR(snap, id, kPosZ) - (az + 0.5)) > 0.75)) continue;
            const auto [bx, by, bz] = pads[(i + 1) % pads.size()];
            ev.mutations.push_back({id, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(bx + 0.5)});
            ev.mutations.push_back({id, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(by + (py - ay))});
            if (cat.dimensions == 3) ev.mutations.push_back({id, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(bz + 0.5)});
            break;
        }
    }
}

void EmitAudioCue(
    const kernel::WorldSnapshot& snap,
    const std::shared_ptr<GenericWorldSharedState>&,
    std::string cue,
    double x, double y, double z,
    kernel::PersistentIdentity,
    kernel::ActionEvaluation& ev
) {
    // 100% Transactional: emit audio event fields only into ActionEvaluation mutations;
    // GenericSpatialProjectionAdapter::SyncFromSnapshot drains committed audio cues post-commit!
    const kernel::PersistentIdentity wpid{10};
    const std::int64_t next_seq = FieldI(snap, wpid, kAudioEventSeq, 0) + 1;
    ev.mutations.push_back({wpid, kRecentAudioCue, kernel::MutationOp::SET, kernel::PropertyValue(std::move(cue))});
    ev.mutations.push_back({wpid, kAudioX, kernel::MutationOp::SET, kernel::PropertyValue(x)});
    ev.mutations.push_back({wpid, kAudioY, kernel::MutationOp::SET, kernel::PropertyValue(y)});
    ev.mutations.push_back({wpid, kAudioZ, kernel::MutationOp::SET, kernel::PropertyValue(z)});
    ev.mutations.push_back({wpid, kAudioEventSeq, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(next_seq))});
    ev.mutations.push_back({wpid, kAudioEventRev, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(snap.revision + 1))});
}

void SyncMsntTreePostCommit(const std::shared_ptr<GenericWorldSharedState>& shared, const kernel::WorldSnapshot& snap) {
    if (!shared || !shared->catalog) return;
    const std::int64_t mask = FieldI(snap, kernel::PersistentIdentity{10}, kMsntCommittedMask, 0);
    std::lock_guard<std::mutex> lock(shared->mutex);
    if (mask == shared->synced_msnt_mask) return;
    for (const auto& m : shared->catalog->msnt_milestones) {
        if (m.node_id == 0) continue;
        const std::int64_t bit = (1LL << (m.node_id & 31u));
        if ((mask & bit) != 0 && (shared->synced_msnt_mask & bit) == 0) {
            static_cast<void>(narrative::CollapseLeafOutcomeToFact(
                shared->msnt_tree, m.node_id, static_cast<core::u64>((std::max<std::int64_t>)(0, snap.time)), m.node_id));
        }
    }
    shared->synced_msnt_mask = mask;
}

void MaterializeStructureEntities(const kernel::WorldSnapshot& snap, const std::shared_ptr<GenericWorldSharedState>& shared,
        kernel::PersistentIdentity& next_id, kernel::ActionEvaluation& ev) {
    for (const auto& cell : shared->generated_block_entities) {
        const auto [x, y, z, cell_id] = cell;
        if (FindAnchoredEntity(snap, x, y, z).IsValid()) continue;
        StagedSpatialEdits terrain(snap, *shared);
        if (terrain.GetCell(x, y, z, driver::SpatialFieldLayer::LAYER_0) == static_cast<core::u32>(cell_id)) {
            CreateBlockEntity(snap, *shared->catalog, *shared->catalog->FindCell(static_cast<std::uint16_t>(cell_id)), x, y, z, next_id, ev);
        }
    }
}

void SettleCombatHit(const kernel::WorldSnapshot& snap, const std::shared_ptr<GenericWorldSharedState>& shared,
                     kernel::PersistentIdentity actor, kernel::PersistentIdentity target, double next_hp,
                     kernel::PersistentIdentity& alloc_id, kernel::ActionEvaluation& ev) {
    const auto& cat = *shared->catalog;
    const auto target_tag = FieldS(snap, target, kClassTag);
    const auto max_hp = FieldR(snap, target, kMaxHp, 20.0);
    const bool is_3d = cat.dimensions == 3;
    const auto ax = FieldR(snap, actor, kPosX), az = FieldR(snap, actor, kPosZ);
    if (target_tag == "boss" && next_hp > 0.0 && next_hp <= max_hp * 0.5 &&
        FieldI(snap, target, kBossPhase, 1) < 2) {
        ev.mutations.push_back({target, kBossPhase, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{2})});
    }
    if (next_hp <= 0.0) {
        ev.mutations.push_back({target, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
        if (actor.value != 10 && target_tag != "boss") {
            for (const auto& drop : cat.defeat_drops)
                if (drop.class_tag == target_tag) AppendItemToContainer(snap, cat, actor, drop.item_id, drop.count, 0, "", alloc_id, ev);
            const std::int64_t xp_gain = (target_tag == "mob") ? 15 : 5;
            const std::int64_t next_xp = FieldI(snap, actor, kXp, 0) + xp_gain;
            ev.mutations.push_back({actor, kXp, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(next_xp))});
            ev.mutations.push_back({actor, kLevel, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(1 + next_xp / 50))});
            if (target_tag == "mob") {
                const std::int64_t coins = FieldI(snap, actor, kCurrencyCopper, 0) + 75;
                ev.mutations.push_back({actor, kCurrencyCopper, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(coins))});
            }
        }
        const std::string bkey = FieldS(snap, target, kSubKind);
        if (const auto* bdef = cat.FindBoss(bkey)) {
            if (bdef->reward_item != 0) {
                AppendItemToContainer(snap, cat, actor, bdef->reward_item, bdef->reward_count, 0, "", alloc_id, ev);
            }
            const kernel::PersistentIdentity wpid{10};
            std::string csv = FieldS(snap, wpid, kDefeatedBossesCsv);
            if (csv.find(bdef->key) == std::string::npos) {
                if (!csv.empty()) csv += ",";
                csv += bdef->key;
                ev.mutations.push_back({wpid, kDefeatedBossesCsv, kernel::MutationOp::SET, kernel::PropertyValue(csv)});
            }
            if (bdef->msnt_node_id != 0) {
                const std::int64_t prev_mask = FieldI(snap, wpid, kMsntCommittedMask, 0);
                ev.mutations.push_back({wpid, kMsntCommittedMask, kernel::MutationOp::SET,
                    kernel::PropertyValue(static_cast<core::i64>(prev_mask | (1LL << (bdef->msnt_node_id & 31u))))});
            }
            if (bdef->triggers_awakened_mode) {
                ev.mutations.push_back({wpid, kAwakenedMode, kernel::MutationOp::SET, kernel::PropertyValue(true)});
                if (bdef->awakened_seed_ore_cell != 0 && shared->grid && shared->grid->IsSpatial()) {
                    StagedSpatialEdits ore_stage(snap, *shared);
                    const std::int32_t cx_base = static_cast<std::int32_t>(std::floor(ax));
                    const std::int32_t cy_base = is_3d ? 18 : static_cast<std::int32_t>(shared->generator->Height() * 3 / 5);
                    for (std::int32_t k = 0; k < 12; ++k) {
                        const std::int32_t ox = cx_base + (k - 6) * 4;
                        const std::int32_t oy = cy_base + (k % 3) * 2;
                        const std::int32_t oz = is_3d ? static_cast<std::int32_t>(std::floor(az)) : 0;
                        ore_stage.SetCell(ox, oy, oz, driver::SpatialFieldLayer::LAYER_0, bdef->awakened_seed_ore_cell);
                        ore_stage.SetCell(ox + 1, oy, oz, driver::SpatialFieldLayer::LAYER_0, bdef->awakened_seed_ore_cell);
                    }
                    ore_stage.EmitAll(alloc_id, ev);
                }
            }
        }
    }
}

// Recompute actor's derived stats via kernel::SchemaStateDerivationEngine (Tier 1 -> Tier 2 armor/accessories/prefixes -> Tier 3 overrides)
void ApplyDerivedActorStats(
    const kernel::WorldSnapshot& snap,
    const GenericContentCatalog& cat,
    kernel::PersistentIdentity actor,
    kernel::ActionEvaluation& ev,
    const HeldItemRef* moved = nullptr, bool equipping = false
) {
    std::map<core::u32, kernel::PropertyValue> base_proto;
    base_proto[kDefense] = kernel::PropertyValue(core::i64{0});
    base_proto[kPickPower] = kernel::PropertyValue(core::i64{1});
    base_proto[kAttackPower] = kernel::PropertyValue(core::i64{2});
    base_proto[kArmorSetBonus] = kernel::PropertyValue(std::string{});

    std::vector<kernel::PrototypeFieldLayer> trait_layers;
    std::int64_t total_def = 0, best_pick = 1, best_atk = 2;
    std::string active_set;
    auto equipped = ListContainerItems(snap, actor, kRelEquipped);
    auto bag = ListContainerItems(snap, actor, kRelContains);
    if (moved) {
        auto& from = equipping ? bag : equipped;
        std::erase_if(from, [&](const HeldItemRef& item) { return item.item_entity == moved->item_entity; });
        (equipping ? equipped : bag).push_back(*moved);
    }
    std::uint64_t layer_id = 1;
    for (const auto& eq : equipped) {
        const auto* idef = cat.FindItem(eq.item_id);
        if (!idef) continue;
        total_def += idef->defense;
        if (!idef->armor_set_id.empty()) active_set = idef->armor_set_id;
        if (const auto* pref = cat.FindPrefix(eq.prefix)) {
            total_def += pref->defense_bonus;
        }
        kernel::PrototypeFieldLayer layer;
        layer.layer_id = layer_id++;
        layer.label = idef->key;
        layer.fields[kDefense] = kernel::PropertyValue(core::i64{total_def});
        trait_layers.push_back(std::move(layer));
    }
    if (!active_set.empty()) {
        if (const auto* aset = cat.FindArmorSet(active_set)) {
            total_def += aset->bonus_defense;
            kernel::PrototypeFieldLayer set_layer;
            set_layer.layer_id = layer_id++;
            set_layer.label = "set:" + aset->set_id;
            set_layer.fields[kDefense] = kernel::PropertyValue(core::i64{total_def});
            set_layer.fields[kArmorSetBonus] = kernel::PropertyValue(aset->set_id);
            trait_layers.push_back(std::move(set_layer));
        }
    }
    const auto include_tool = [&](const HeldItemRef& bi) {
        const auto* idef = cat.FindItem(bi.item_id);
        if (!idef) return;
        std::int64_t pwr = idef->pick_power;
        double atk = static_cast<double>(idef->attack);
        if (const auto* pref = cat.FindPrefix(bi.prefix)) {
            pwr += pref->pick_bonus;
            atk *= pref->damage_mult;
        }
        if (pwr > best_pick) best_pick = pwr;
        if (static_cast<std::int64_t>(std::round(atk)) > best_atk) best_atk = static_cast<std::int64_t>(std::round(atk));
    };
    for (const auto& item : bag) include_tool(item);
    for (const auto& item : equipped) include_tool(item);
    if (const auto* set = cat.FindArmorSet(active_set)) best_atk = static_cast<std::int64_t>(std::round(static_cast<double>(best_atk) * set->bonus_damage_mult));
    kernel::PrototypeFieldLayer tool_layer;
    tool_layer.layer_id = layer_id++;
    tool_layer.label = "tools";
    tool_layer.fields[kPickPower] = kernel::PropertyValue(core::i64{best_pick});
    tool_layer.fields[kAttackPower] = kernel::PropertyValue(core::i64{best_atk});
    trait_layers.push_back(std::move(tool_layer));

    const auto derived = kernel::SchemaStateDerivationEngine::DeriveDefaultFields(base_proto, trait_layers);
    for (const auto& [fid, val] : derived) {
        if (snap.ReadField(actor, fid) != val)
            ev.mutations.push_back({actor, fid, kernel::MutationOp::SET, val});
    }
}

// 2D enclosed housing flood-fill validator (walls + door + light + chair + table)
using HouseSeat = std::pair<std::int32_t, std::int32_t>;

std::optional<HouseSeat> FindEnclosedHouse(StagedSpatialEdits& field, const GenericContentCatalog& cat, HouseSeat start) {
    const auto [seed_x, seed_y] = start;
    std::queue<std::pair<std::int32_t, std::int32_t>> q;
    std::set<std::pair<std::int32_t, std::int32_t>> visited;
    q.push({seed_x, seed_y});
    visited.insert({seed_x, seed_y});

    bool has_light = false, has_table = false, has_door = false;
    std::optional<HouseSeat> seat;
    int wall_cells = 0;
    constexpr int kMaxArea = 180;
    while (!q.empty() && static_cast<int>(visited.size()) < kMaxArea) {
        const auto [x, y] = q.front();
        q.pop();
        const auto fg = static_cast<std::uint16_t>(field.GetCell(x, y, 0, driver::SpatialFieldLayer::LAYER_0));
        const auto wall = static_cast<std::uint8_t>(field.GetCell(x, y, 0, driver::SpatialFieldLayer::LAYER_1));
        if (wall != 0) ++wall_cells;
        if (const auto* cd = cat.FindCell(fg)) {
            if (cd->light_r > 0 || cd->light_g > 0 || cd->light_b > 0) has_light = true;
            if (cd->key.find("chair") != std::string::npos && (!seat || HouseSeat{x, y} < *seat)) seat = HouseSeat{x, y};
            if (cd->key.find("table") != std::string::npos) has_table = true;
            if (cd->key.find("door") != std::string::npos) has_door = true;
        }
        static constexpr int kDx[4] = {-1, 1, 0, 0};
        static constexpr int kDy[4] = {0, 0, -1, 1};
        for (int i = 0; i < 4; ++i) {
            const int nx = x + kDx[i], ny = y + kDy[i];
            if (visited.contains({nx, ny})) continue;
            const auto nfg = static_cast<std::uint16_t>(field.GetCell(nx, ny, 0, driver::SpatialFieldLayer::LAYER_0));
            const auto* ncd = cat.FindCell(nfg);
            if (ncd && ncd->key.find("door") != std::string::npos) {
                has_door = true;
                if (ncd->solid) continue;
            }
            if (ncd && ncd->solid) continue;
            visited.insert({nx, ny});
            q.push({nx, ny});
        }
    }
    const int area = static_cast<int>(visited.size());
    return area >= 12 && area < kMaxArea && wall_cells >= (area / 2) && has_light && has_table && has_door ? seat : std::nullopt;
}

std::map<kernel::PersistentIdentity, HouseSeat> AssignTownHousing(const kernel::WorldSnapshot& snap, GenericWorldSharedState& shared) {
    std::map<kernel::PersistentIdentity, HouseSeat> homes;
    const auto& cat = *shared.catalog;
    if (!cat.enclosure_housing_enabled || !shared.generator) return homes;
    const auto* chair = cat.FindCellByKey("chair");
    if (!chair) return homes;
    StagedSpatialEdits field(snap, shared);
    std::set<HouseSeat> seats, rooms;
    for (const auto& structure : cat.structure_templates) {
        const auto anchor = shared.generator->StructureAnchor(structure);
        for (const auto& c : structure.cells)
            if (c.fg_cell == chair->id) seats.emplace(anchor[0] + c.dx, anchor[1] + c.dy);
    }
    for (const auto& [key, entity] : field.SnapshotChunks()) {
        const auto [cx, cy, cz] = key;
        const auto& layer = field.SimulationPartition({cx, cy, cz}, entity).layers[0];
        if (!layer.MayContain(chair->id)) continue;
        for (int y = 0; y < field.SizeY(); ++y)
            for (int x = 0; x < field.SizeX(); ++x)
                if (layer.Get(static_cast<std::size_t>(y) * field.SizeX() + x) == chair->id)
                    seats.emplace(cx * field.SizeX() + x, cy * field.SizeY() + y);
    }
    for (const auto& seat : seats) {
        if (field.GetCell(seat.first, seat.second, 0, driver::SpatialFieldLayer::LAYER_0) == chair->id)
            if (const auto room = FindEnclosedHouse(field, cat, seat)) rooms.insert(*room);
    }
    std::vector<kernel::PersistentIdentity> waiting;
    for (const auto& [id, _] : snap.entities) {
        if (!FieldB(snap, id, kAlive) || FieldS(snap, id, kClassTag) != "npc") continue;
        const HouseSeat previous{static_cast<int>(std::floor(FieldR(snap, id, kSpawnX))), static_cast<int>(std::floor(FieldR(snap, id, kSpawnY)))};
        if (FieldB(snap, id, kHomeValid) && rooms.erase(previous)) homes.emplace(id, previous);
        else waiting.push_back(id);
    }
    for (const auto id : waiting) {
        if (rooms.empty()) break;
        const double px = FieldR(snap, id, kPosX), py = FieldR(snap, id, kPosY);
        const auto distance = [&](HouseSeat seat) { return std::hypot(seat.first + 0.5 - px, seat.second + 0.5 - py); };
        const auto closest = std::min_element(rooms.begin(), rooms.end(), [&](HouseSeat a, HouseSeat b) { return distance(a) < distance(b); });
        homes.emplace(id, *closest);
        rooms.erase(closest);
    }
    return homes;
}

// Helper: build WorldModelDefinition skeleton with valid contract & temporal evolution callbacks
} // namespace

std::shared_ptr<GenericWorldSharedState> CreateGenericWorldSharedState(
    GenericContentCatalog catalog,
    std::string seed_text,
    std::int32_t world_w,
    std::int32_t world_h,
    std::span<const std::string> driver_capabilities
) {
    auto state = std::make_shared<GenericWorldSharedState>();
    const auto cat_ptr = std::make_shared<const GenericContentCatalog>(std::move(catalog));
    state->catalog = cat_ptr;
    if (cat_ptr->dimensions==0) return state;
    const auto gen_ptr = std::make_shared<const GenericTerrainGenerator>(*cat_ptr, std::move(seed_text), 0ULL, world_w, world_h);
    state->generator = gen_ptr;
    for (const auto& structure : cat_ptr->structure_templates) {
        const auto anchor = gen_ptr->StructureAnchor(structure);
        for (const auto& entry : structure.cells) {
            const auto* cell = cat_ptr->FindCell(entry.fg_cell);
            if (entry.clear_cell || !cell || cell->block_entity_kind.empty()) continue;
            const auto x = anchor[0] + entry.dx, y = anchor[1] + entry.dy, z = anchor[2] + entry.dz;
            if (gen_ptr->SampleAt(x, y, z).fg_cell == entry.fg_cell)
                state->generated_block_entities.push_back({x, y, z, entry.fg_cell});
        }
    }
    std::sort(state->generated_block_entities.begin(), state->generated_block_entities.end());
    state->generated_block_entities.erase(std::unique(state->generated_block_entities.begin(), state->generated_block_entities.end()),
                                          state->generated_block_entities.end());
    state->grid = std::make_shared<GenericSpatialProjectionAdapter>(cat_ptr, gen_ptr);
    state->projection=state->grid;
    state->enabled_driver_capabilities.assign(driver_capabilities.begin(), driver_capabilities.end());

    DynamicsBindings b{};
    b.is_3d = (cat_ptr->dimensions == 3);
    b.fire_cell_id = cat_ptr->fire_cell;
    b.enabled_capabilities = state->enabled_driver_capabilities;
    auto weak_proj = std::weak_ptr<GenericSpatialProjectionAdapter>(state->grid);
    b.is_solid_cell = [weak_proj](core::i32 x, core::i32 y, core::i32 z) -> bool {
        if (auto p = weak_proj.lock()) return p->QueryCell(x, y, z).solid;
        return false;
    };
    b.sample_layer_cell = [weak_proj, cat_ptr](core::i32 x, core::i32 y, core::i32 z, core::u8 layer) -> core::u32 {
        auto p = weak_proj.lock();
        if (!p || !cat_ptr || cat_ptr->dimensions == 0) return 0u;
        const auto q = p->QueryCell(x, y, z);
        if (layer == 2u) return driver::PackFluidCell(q.fluid_type, q.fluid_level);
        const auto& field = p->Field();
        const auto [coord, lx, ly, lz, lin] = field.Locate(x, y, cat_ptr->dimensions == 3 ? z : 0);
        (void)lx; (void)ly; (void)lz;
        if (const auto* part = field.FindPartition(coord); part && layer < 4u) {
            return part->layers[layer].Get(lin);
        }
        const auto smp = p->Generator().SampleAt(x, y, z);
        if (layer == 0u) return smp.fg_cell;
        if (layer == 1u) return smp.wall;
        if (layer == 3u) return driver::PackSignalLight(0, 0, p->Generator().SampleLight(smp));
        return 0u;
    };
    if (RegisterDynamics(state->capability_router,b,100)!=core::ErrorCode::SUCCESS) return {};

    // Seed MSNT progression milestones from pure data catalog.
    for (const auto& m : cat_ptr->msnt_milestones) {
        narrative::MSNTNodePOD node{};
        node.node_id = m.node_id;
        node.parent_node_id = m.parent_node_id;
        node.node_type = (m.parent_node_id == 0xFFFFFFFFu)
            ? narrative::MSNTNodeType::NODE_ROOT_FACT
            : narrative::MSNTNodeType::NODE_LEAF_OUTCOME;
        node.state = (m.parent_node_id == 0xFFFFFFFFu)
            ? narrative::MSNTNodeState::STATE_COMMITTED_FACT
            : narrative::MSNTNodeState::STATE_ACTIVE;
        node.premise_condition_mask = m.fact_bit;
        static_cast<void>(state->msnt_tree.AddNode(node));
    }
    return state;
}

std::vector<std::shared_ptr<const NativeModelProvider>> CreateProviders(
    const std::shared_ptr<GenericWorldSharedState>& shared,
    std::span<const std::string> requested_capabilities
) {

    if (!shared || !shared->generator || !shared->grid) return {};
    const std::set<std::string> wanted(requested_capabilities.begin(),requested_capabilities.end());

    std::vector<std::shared_ptr<const NativeModelProvider>> providers;

    // 1. worldloom.model.spatial_terrain.v1
    if (wanted.contains(std::string(kBuiltinCapabilitySpatialTerrain))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilitySpatialTerrain),
            {{kTickSpatialTerrain, {"worldloom.spatial_terrain.tick", 1, 0x4011ULL}}},
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition tick;
                ConfigureSimulationSnapshot(tick, shared);
                tick.source = {"worldloom.spatial_terrain.tick", 1, 0x4011ULL};
                tick.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    SyncMsntTreePostCommit(shared, snap);
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    const kernel::PersistentIdentity wpid{10};
                    auto next_id = NextFreeEntityId(snap);
                    MaterializeStructureEntities(snap, shared, next_id, ev);
                    const std::int64_t next_tick = FieldI(snap, wpid, kWorldTick, 0) + 1;
                    ev.mutations.push_back({wpid, kWorldTick, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(next_tick))});
                    return ev;
                };
                return rt.RegisterRuleSet(kTickSpatialTerrain, tick);
            },
            [shared](const kernel::WorldSnapshot&, kernel::PersistentIdentity, std::string_view,
                     WorldModelQueryResult* out, std::string*) {
                out->knowledge = WorldModelKnowledge::KNOWN;
                const std::string dig = (shared && shared->generator) ? shared->generator->ComputeSeedDigest(1) : "";
                out->value = kernel::PropertyValue("{\"seed_digest\":\"" + dig + "\"}");
                out->source = std::string(kBuiltinCapabilitySpatialTerrain);
                return core::ErrorCode::SUCCESS;
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilitySpatialTerrain), std::move(m)));
    }

    // 2. worldloom.model.spatial_edit.v1 (Spec 24 preconditions + companions + RGB wire layer)
    if (wanted.contains(std::string(kBuiltinCapabilitySpatialEdit))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilitySpatialEdit),
            {{kSpatialEdit, {"worldloom.spatial_edit.op", 1, 0x4001ULL}}},
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition rule;
                ConfigureSimulationSnapshot(rule, shared);
                rule.source = {"worldloom.spatial_edit.op", 1, 0x4001ULL};
                rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    if (!shared || !shared->catalog || !shared->grid) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Spatial projection unavailable";
                        return ev;
                    }
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params)) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Invalid spatial_edit JSON payload";
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const std::string op = ReadS(params, "op", "mine");
                    const std::string actor_name = ReadS(params, "player", ReadS(params, "actor", ""));
                    kernel::PersistentIdentity actor = actor_name.empty()
                        ? snap.request.actor
                        : FindEntityByClassAndName(snap, "player", actor_name);
                    if (!actor.IsValid()) actor = snap.request.actor;

                    const auto cx_cell = static_cast<std::int32_t>(ReadI(params, "x", 0));
                    const auto cy_cell = static_cast<std::int32_t>(ReadI(params, "y", 0));
                    const auto cz_cell = cat.dimensions == 3 ? static_cast<std::int32_t>(ReadI(params, "z", 0)) : 0;
                    const bool creative = actor.value == 10 || FieldS(snap, actor, kGameMode, "survival") == "creative";

                    // Precondition 1: Reach distance check (unless creative or authority entity {10})
                    if (!creative && actor.value != 10 && snap.HasEntity(actor)) {
                        const double px = FieldR(snap, actor, kPosX);
                        const double py = FieldR(snap, actor, kPosY);
                        const double pz = cat.dimensions == 3 ? FieldR(snap, actor, kPosZ) : 0.0;
                        const double dx = (static_cast<double>(cx_cell) + 0.5) - px;
                        const double dy = (static_cast<double>(cy_cell) + 0.5) - py;
                        const double dz = cat.dimensions == 3 ? ((static_cast<double>(cz_cell) + 0.5) - pz) : 0.0;
                        const double max_reach = (cat.dimensions == 3) ? 6.5 : 8.5;
                        if (dx * dx + dy * dy + dz * dz > max_reach * max_reach) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Target cell out of reach";
                            return ev;
                        }
                    }

                    StagedSpatialEdits staged(snap, *shared);
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);

                    if (op == "mine_wall") {
                        const auto wall = staged.GetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_1);
                        if (!wall) { ev.state = kernel::ActionState::REJECTED; ev.reason = "No wall at target cell"; return ev; }
                        staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_1, 0);
                        staged.EmitAll(alloc_id, ev);
                        for (const auto& item : cat.items) {
                            if (item.place_wall != wall) continue;
                            AppendItemToContainer(snap, cat, actor, item.id, 1, 0, "", alloc_id, ev);
                            break;
                        }
                        EmitAudioCue(snap, shared, "mine", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "mine") {
                        const auto cur_cell = static_cast<std::uint16_t>(staged.GetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_0));
                        const auto* cdef = cat.FindCell(cur_cell);
                        if (cur_cell == 0 || !cdef) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Cell is already empty";
                            return ev;
                        }
                        if (!creative && cdef->hardness >= 255) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Cell is unbreakable";
                            return ev;
                        }
                        const std::int64_t pick = FieldI(snap, actor, kPickPower, 1);
                        if (!creative && cdef->hardness > pick) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Insufficient tool power for cell hardness";
                            return ev;
                        }
                        // Transactional staged clear + light decay + container refund + drop + XP + tool wear
                        staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_0, 0);
                        staged.UpdateBlockLight(cx_cell, cy_cell, cz_cell, cat);
                        staged.EmitAll(alloc_id, ev);
                        if (const auto anchored = FindAnchoredEntity(snap, cx_cell, cy_cell, cz_cell); anchored.IsValid()) {
                            for (const auto& inside : ListContainerItems(snap, anchored, kRelContains)) {
                                AppendItemToContainer(snap, cat, actor, inside.item_id, inside.count,
                                    static_cast<std::int32_t>(inside.durability), inside.prefix, alloc_id, ev);
                                ev.mutations.push_back({inside.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, inside.rel_id, {}});
                            }
                            ev.mutations.push_back({anchored, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                        }
                        if (cdef->drop_item != 0 && actor.value != 10) {
                            AppendItemToContainer(snap, cat, actor, cdef->drop_item, 1, 0, "", alloc_id, ev);
                        }
                        if (actor.value != 10) {
                            const std::int64_t xp_gain = (cdef->hardness >= 2) ? 5 : 1;
                            const std::int64_t next_xp = FieldI(snap, actor, kXp, 0) + xp_gain;
                            ev.mutations.push_back({actor, kXp, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(next_xp))});
                            ev.mutations.push_back({actor, kLevel, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(1 + next_xp / 50))});
                            if (!creative && cat.hunger_enabled) {
                                const double nh = (std::max)(0.0, FieldR(snap, actor, kHunger, 20.0) - 0.02);
                                ev.mutations.push_back({actor, kHunger, kernel::MutationOp::SET, kernel::PropertyValue(nh)});
                            }
                            const auto bag = ListContainerItems(snap, actor, kRelContains);
                            for (const auto& it : bag) {
                                const auto* idef = cat.FindItem(it.item_id);
                                if (idef && idef->category == "tool" && it.durability > 0) {
                                    const std::int64_t next_dur = it.durability - 1;
                                    if (next_dur <= 0) {
                                        ev.mutations.push_back({it.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                        ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, it.rel_id, {}});
                                    } else {
                                        ev.mutations.push_back({it.item_entity, kItemDurability, kernel::MutationOp::SET,
                                            kernel::PropertyValue(static_cast<core::i64>(next_dur))});
                                    }
                                    break;
                                }
                            }
                        }
                        EmitAudioCue(snap, shared, "mine", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    if (op == "place" || op == "place_wall") {
                        auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id"));
                        const auto* idef = item_id ? cat.FindItem(item_id) : nullptr;
                        const auto place_cell = idef ? idef->place_cell : static_cast<std::uint16_t>(ReadI(params, "cell_id"));
                        const auto place_wall = idef ? idef->place_wall : static_cast<std::uint8_t>(ReadI(params, "wall_id"));
                        const bool wall = op == "place_wall" || (place_cell == 0 && place_wall != 0);
                        if (wall && (!place_wall || std::none_of(cat.walls.begin(), cat.walls.end(), [&](const auto& w) { return w.id == place_wall; }))) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Unknown wall material"; return ev;
                        }
                        if (!item_id && !creative && actor.value != 10) {
                            const auto material = std::find_if(cat.items.begin(), cat.items.end(), [&](const auto& i) {
                                return wall ? i.place_wall == place_wall : place_cell != 0 && i.place_cell == place_cell;
                            });
                            if (material != cat.items.end()) item_id = material->id;
                        }
                        if (!wall && FindAnchoredEntity(snap, cx_cell, cy_cell, cz_cell).IsValid()) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Remove the existing fixture before placing a block"; return ev;
                        }
                        const auto* cdef = cat.FindCell(place_cell);
                        if (!wall && (place_cell == 0 || !cdef)) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Item cannot be placed as a spatial cell";
                            return ev;
                        }
                        if (!wall && cdef->solid) {
                            for (const auto& [eid, _] : snap.entities) {
                                if (!FieldB(snap, eid, kAlive, true)) continue;
                                const std::string tg = FieldS(snap, eid, kClassTag);
                                if (tg != "player" && tg != "npc") continue;
                                const double ex = FieldR(snap, eid, kPosX), ey = FieldR(snap, eid, kPosY), ez = FieldR(snap, eid, kPosZ);
                                const double hx = FieldR(snap, eid, kHalfX, 0.35), hy = FieldR(snap, eid, kHalfY, 0.9), hz = FieldR(snap, eid, kHalfZ, 0.35);
                                const bool ox = (ex + hx > cx_cell) && (ex - hx < cx_cell + 1.0);
                                const bool oy = (ey + hy > cy_cell) && (ey - hy < cy_cell + 1.0);
                                const bool oz = cat.dimensions == 3 ? ((ez + hz > cz_cell) && (ez - hz < cz_cell + 1.0)) : true;
                                if (ox && oy && oz) {
                                    ev.state = kernel::ActionState::REJECTED;
                                    ev.reason = "Placement overlaps an actor bounding box";
                                    return ev;
                                }
                            }
                        }
                        if (!creative && actor.value != 10) {
                            bool consumed = false;
                            for (const auto& bi : ListContainerItems(snap, actor, kRelContains)) {
                                if (bi.item_id == item_id && bi.count > 0) {
                                    if (bi.count == 1) {
                                        ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                        ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                    } else {
                                        ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                            kernel::PropertyValue(static_cast<core::i64>(bi.count - 1))});
                                    }
                                    consumed = true;
                                    break;
                                }
                            }
                            if (!consumed) {
                                ev.state = kernel::ActionState::REJECTED;
                                ev.reason = "Required item not in inventory";
                                return ev;
                            }
                        }
                        if (wall) {
                            staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_1, place_wall);
                            staged.EmitAll(alloc_id, ev);
                            EmitAudioCue(snap, shared, "place", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_0, place_cell);
                        if (cdef->fluid_type != 0) {
                            staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_2, driver::PackFluidCell(cdef->fluid_type, 255));
                        }
                        staged.UpdateBlockLight(cx_cell, cy_cell, cz_cell, cat);
                        staged.EmitAll(alloc_id, ev);
                        if (!cdef->block_entity_kind.empty() && !FindAnchoredEntity(snap, cx_cell, cy_cell, cz_cell).IsValid()) {
                            CreateBlockEntity(snap, cat, *cdef, cx_cell, cy_cell, cz_cell, alloc_id, ev);
                        }
                        EmitAudioCue(snap, shared, "place", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    if (op == "place_signal" || op == "remove_signal") {
                        const auto ch = static_cast<std::uint32_t>(std::clamp<std::int64_t>(ReadI(params, "channel", 0), 0, 2));
                        const std::uint32_t bit = (1u << (24u + ch));
                        const auto prev = driver::NormalizePackageSignalLight(staged.GetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_3));
                        const std::uint32_t next = (op == "place_signal") ? (prev | bit) : (prev & ~bit);
                        staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_3, next);
                        staged.EmitAll(alloc_id, ev);
                        EmitAudioCue(snap, shared, "wire", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    if (op == "interact" || op == "toggle" || op == "ignite") {
                        const auto cur_cell = static_cast<std::uint16_t>(staged.GetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_0));
                        const auto* cdef = cat.FindCell(cur_cell);
                        if (op == "ignite" && !creative) {
                            const auto tools = ListContainerItems(snap, actor, kRelContains);
                            const auto equipped = ListContainerItems(snap, actor, kRelEquipped);
                            const auto igniter = [&](const auto& item) { return cat.flint_item && item.item_id == cat.flint_item; };
                            if (std::none_of(tools.begin(), tools.end(), igniter) && std::none_of(equipped.begin(), equipped.end(), igniter)) {
                                ev.state = kernel::ActionState::REJECTED; ev.reason = "Ignition requires a fire starter"; return ev;
                            }
                        }
                        if ((cat.tnt_cell != 0 && cur_cell == cat.tnt_cell) || (cdef && cdef->key == "tnt")) {
                            staged.DetonateExplosion(cx_cell, cy_cell, cz_cell, 3, cat, ev);
                            staged.EmitAll(alloc_id, ev);
                            EmitAudioCue(snap, shared, "explode", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        if (op == "ignite" && cat.fire_cell != 0) {
                            staged.SetCell(cx_cell, cy_cell + (cat.dimensions == 3 ? 1 : -1), cz_cell, driver::SpatialFieldLayer::LAYER_0, cat.fire_cell);
                            staged.EmitAll(alloc_id, ev);
                            EmitAudioCue(snap, shared, "ignite", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        if (cdef && cdef->block_entity_kind == "bed" && actor.value != 10) {
                            ev.mutations.push_back({actor, kSpawnX, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<double>(cx_cell) + 0.5)});
                            ev.mutations.push_back({actor, kSpawnY, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<double>(cy_cell) + (cat.dimensions == 3 ? 1.0 : -1.0))});
                            ev.mutations.push_back({actor, kSpawnZ, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<double>(cz_cell) + 0.5)});
                            EmitAudioCue(snap, shared, "bind_spawn", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        if (cdef && cdef->toggle_pair_id != 0) {
                            staged.SetCell(cx_cell, cy_cell, cz_cell, driver::SpatialFieldLayer::LAYER_0, cdef->toggle_pair_id);
                            staged.UpdateBlockLight(cx_cell, cy_cell, cz_cell, cat);
                            staged.EmitAll(alloc_id, ev);
                            EmitAudioCue(snap, shared, "toggle", cx_cell + 0.5, cy_cell + 0.5, cz_cell + 0.5, actor, ev);
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    ev.state = kernel::ActionState::REJECTED;
                    ev.reason = "Unsupported spatial_edit op: " + op;
                    return ev;
                };
                return rt.RegisterRuleSet(kSpatialEdit, rule);
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilitySpatialEdit), std::move(m)));
    }

    // 3. worldloom.model.kinematics_vitals.v1 (SweptAABB3D/2D + SchemaStateDerivationEngine + survival homeostasis)
    if (wanted.contains(std::string(kBuiltinCapabilityKinematicsVitals))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilityKinematicsVitals),
            {
                {kJoinOrMove, {"worldloom.kinematics_vitals.op", 1, 0x4002ULL}},
                {kTickKinematicsVitals, {"worldloom.kinematics_vitals.tick", 1, 0x4012ULL}},
            },
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition op_rule;
                ConfigureSimulationSnapshot(op_rule, shared);
                op_rule.source = {"worldloom.kinematics_vitals.op", 1, 0x4002ULL};
                op_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params) || !shared || !shared->catalog) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Invalid kinematics_vitals payload";
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const std::string op = ReadS(params, "op", "join");
                    const std::string pname = ReadS(params, "player", ReadS(params, "name", "player-1"));
                    kernel::PersistentIdentity pid = FindEntityByClassAndName(snap, "player", pname);
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);

                    if (op == "join") {
                        if (pid.IsValid()) {
                            ev.mutations.push_back({pid, kPresenceState, kernel::MutationOp::SET, kernel::PropertyValue(std::string("active"))});
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        const double sx = cat.dimensions == 3 ? 8.5 : static_cast<double>(shared->generator->Width() / 2) + 0.5;
                        const double sy = cat.dimensions == 3
                            ? static_cast<double>(shared->generator->SurfaceHeight3D(8, 8)) + 2.0
                            : static_cast<double>(shared->generator->SurfaceY2D(shared->generator->Width() / 2)) - 2.0;
                        const double sz = cat.dimensions == 3 ? 8.5 : 0.0;
                        pid = alloc_id;
                        alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                        kernel::EntityCreation create;
                        create.identity = pid;
                        create.fields[kClassTag] = kernel::PropertyValue(std::string("player"));
                        create.fields[kAlive] = kernel::PropertyValue(true);
                        create.fields[kName] = kernel::PropertyValue(pname);
                        create.fields[kPosX] = kernel::PropertyValue(sx);
                        create.fields[kPosY] = kernel::PropertyValue(sy);
                        create.fields[kPosZ] = kernel::PropertyValue(sz);
                        create.fields[kSpawnX] = kernel::PropertyValue(sx);
                        create.fields[kSpawnY] = kernel::PropertyValue(sy);
                        create.fields[kSpawnZ] = kernel::PropertyValue(sz);
                        create.fields[kHalfX] = kernel::PropertyValue(0.35);
                        create.fields[kHalfY] = kernel::PropertyValue(0.90);
                        create.fields[kHalfZ] = kernel::PropertyValue(cat.dimensions == 3 ? 0.35 : 0.50);
                        create.fields[kGrounded] = kernel::PropertyValue(true);
                        create.fields[kGameMode] = kernel::PropertyValue(
                            std::string(shared->creative_on_first_join ? "creative" : "survival"));
                        create.fields[kPresenceState] = kernel::PropertyValue(std::string("active"));
                        create.fields[kHp] = kernel::PropertyValue(cat.dimensions == 2 ? 100.0 : 20.0);
                        create.fields[kMaxHp] = kernel::PropertyValue(cat.dimensions == 2 ? 100.0 : 20.0);
                        create.fields[kMana] = kernel::PropertyValue(cat.mana_enabled ? 20.0 : 0.0);
                        create.fields[kMaxMana] = kernel::PropertyValue(cat.mana_enabled ? 20.0 : 0.0);
                        create.fields[kHunger] = kernel::PropertyValue(cat.hunger_enabled ? 20.0 : 20.0);
                        create.fields[kMaxHunger] = kernel::PropertyValue(20.0);
                        create.fields[kBreath] = kernel::PropertyValue(10.0);
                        create.fields[kMaxSlots] = kernel::PropertyValue(core::i64{36});
                        create.fields[kEquipSlots] = kernel::PropertyValue(core::i64{6});
                        create.fields[kCurrencyCopper] = kernel::PropertyValue(core::i64{2500});
                        create.fields[kLevel] = kernel::PropertyValue(core::i64{1});
                        std::int64_t init_pick = 1;
                        std::int64_t init_atk = 2;
                        for (const auto& sk : cat.starter_kit) {
                            if (const auto* idef = cat.FindItem(sk.item_id)) {
                                std::int64_t pwr = idef->pick_power;
                                double atk = static_cast<double>(idef->attack);
                                if (const auto* pref = cat.FindPrefix(sk.prefix)) {
                                    pwr += pref->pick_bonus;
                                    atk *= pref->damage_mult;
                                }
                                if (pwr > init_pick) init_pick = pwr;
                                if (static_cast<std::int64_t>(std::round(atk)) > init_atk) {
                                    init_atk = static_cast<std::int64_t>(std::round(atk));
                                }
                            }
                        }
                        create.fields[kPickPower] = kernel::PropertyValue(core::i64{init_pick});
                        create.fields[kAttackPower] = kernel::PropertyValue(core::i64{init_atk});
                        PushCompleteEntityCreation(*shared->catalog, ev, std::move(create));
                        MaterializeStructureEntities(snap, shared, alloc_id, ev);
                        std::int64_t sk_slot = 0;
                        for (const auto& sk : cat.starter_kit) {
                            AppendItemToContainer(snap, cat, pid, sk.item_id, sk.count, sk.durability, sk.prefix, alloc_id, ev, kRelContains, sk_slot++);
                        }
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (!pid.IsValid()) pid = snap.request.actor;
                    if (!snap.HasEntity(pid)) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Actor not found";
                        return ev;
                    }

                    if (op == "move" || op == "sync_pose") {
                        const double cur_x = FieldR(snap, pid, kPosX), cur_y = FieldR(snap, pid, kPosY), cur_z = FieldR(snap, pid, kPosZ);
                        const double nx = ReadR(params, "x", cur_x + ReadR(params, "dx", 0.0));
                        const double ny = ReadR(params, "y", cur_y + ReadR(params, "dy", 0.0));
                        const double nz = cat.dimensions == 3 ? ReadR(params, "z", cur_z + ReadR(params, "dz", 0.0)) : 0.0;
                        if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz)) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Non-finite target coordinates";
                            return ev;
                        }
                        if (FieldS(snap, pid, kGameMode, "survival") != "spectator") {
                            const double ddx = nx - cur_x;
                            const double ddy = ny - cur_y;
                            const double ddz = nz - cur_z;
                            if (ddx * ddx + ddy * ddy + ddz * ddz > 24.0 * 24.0) {
                                ev.state = kernel::ActionState::REJECTED;
                                ev.reason = "Displacement exceeds anti-teleport limit";
                                return ev;
                            }
                        }
                        const double vx = ReadR(params, "vx", FieldR(snap, pid, kVelX));
                        const double vy = ReadR(params, "vy", FieldR(snap, pid, kVelY));
                        const double vz = ReadR(params, "vz", FieldR(snap, pid, kVelZ));
                        const double yaw = ReadR(params, "yaw", FieldR(snap, pid, kYaw));
                        const double pitch = ReadR(params, "pitch", FieldR(snap, pid, kPitch));
                        const bool grounded = ReadB(params, "grounded", FieldB(snap, pid, kGrounded, true));
                        const std::int64_t iseq = ReadI(params, "input_seq", FieldI(snap, pid, kInputSeq, 0));
                        ev.mutations.push_back({pid, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(nx)});
                        ev.mutations.push_back({pid, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(ny)});
                        ev.mutations.push_back({pid, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(nz)});
                        ev.mutations.push_back({pid, kVelX, kernel::MutationOp::SET, kernel::PropertyValue(vx)});
                        ev.mutations.push_back({pid, kVelY, kernel::MutationOp::SET, kernel::PropertyValue(vy)});
                        ev.mutations.push_back({pid, kVelZ, kernel::MutationOp::SET, kernel::PropertyValue(vz)});
                        ev.mutations.push_back({pid, kYaw, kernel::MutationOp::SET, kernel::PropertyValue(yaw)});
                        ev.mutations.push_back({pid, kPitch, kernel::MutationOp::SET, kernel::PropertyValue(pitch)});
                        ev.mutations.push_back({pid, kGrounded, kernel::MutationOp::SET, kernel::PropertyValue(grounded)});
                        ev.mutations.push_back({pid, kInputSeq, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(iseq))});
                        // Fall damage on hard impact in survival mode
                        if (grounded && FieldS(snap, pid, kGameMode, "survival") == "survival") {
                            const double fdist = FieldR(snap, pid, kFallDistance, 0.0);
                            if (fdist > 4.0) {
                                const double fdmg = (fdist - 3.0) * (cat.dimensions == 2 ? 6.0 : 1.0);
                                const double nhp = (std::max)(0.0, FieldR(snap, pid, kHp) - fdmg);
                                ev.mutations.push_back({pid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(nhp)});
                                if (nhp <= 0.0) ev.mutations.push_back({pid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                            }
                            ev.mutations.push_back({pid, kFallDistance, kernel::MutationOp::SET, kernel::PropertyValue(0.0)});
                        }
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "set_gamemode") {
                        const std::string gm = ReadS(params, "mode", "survival");
                        if (gm != "survival" && gm != "creative" && gm != "spectator") {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Unsupported game mode";
                            return ev;
                        }
                        ev.mutations.push_back({pid, kGameMode, kernel::MutationOp::SET, kernel::PropertyValue(gm)});
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "respawn") {
                        if (FieldB(snap, pid, kAlive) && FieldR(snap, pid, kHp) > 0) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Only a defeated player can respawn"; return ev;
                        }
                        ev.mutations.push_back({pid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(true)});
                        ev.mutations.push_back({pid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(FieldR(snap, pid, kMaxHp, 20.0))});
                        ev.mutations.push_back({pid, kHunger, kernel::MutationOp::SET, kernel::PropertyValue(FieldR(snap, pid, kMaxHunger, 20.0))});
                        ev.mutations.push_back({pid, kBreath, kernel::MutationOp::SET, kernel::PropertyValue(10.0)});
                        ev.mutations.push_back({pid, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(FieldR(snap, pid, kSpawnX, 8.5))});
                        ev.mutations.push_back({pid, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(FieldR(snap, pid, kSpawnY, 40.0))});
                        ev.mutations.push_back({pid, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(FieldR(snap, pid, kSpawnZ, 8.5))});
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "consume") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const auto* idef = cat.FindItem(item_id);
                        if (!idef || (!idef->heal_hp && !idef->heal_mana && !idef->feed_hunger &&
                            !idef->permanent_max_hp && !idef->permanent_max_mana && idef->status_effect.empty())) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Item has no consumption effect"; return ev;
                        }
                        if (idef->potion_cooldown_ticks > 0 && FieldI(snap, pid, kPotionCooldown, 0) > 0) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Potion cooldown active";
                            return ev;
                        }
                        bool found = false;
                        for (const auto& bi : ListContainerItems(snap, pid, kRelContains)) {
                            if (bi.item_id == item_id && bi.count > 0) {
                                if (bi.count == 1) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - 1))});
                                }
                                found = true;
                                break;
                            }
                        }
                        if (!found) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Item not in inventory"; return ev; }
                        double max_hp = FieldR(snap, pid, kMaxHp, 20.0) + static_cast<double>(idef->permanent_max_hp);
                        double max_mp = FieldR(snap, pid, kMaxMana, 20.0) + static_cast<double>(idef->permanent_max_mana);
                        double hp = (std::min)(max_hp, FieldR(snap, pid, kHp, max_hp) + static_cast<double>(idef->heal_hp + idef->permanent_max_hp));
                        double mp = (std::min)(max_mp, FieldR(snap, pid, kMana, max_mp) + static_cast<double>(idef->heal_mana + idef->permanent_max_mana));
                        double hung = (std::min)(FieldR(snap, pid, kMaxHunger, 20.0), FieldR(snap, pid, kHunger, 20.0) + static_cast<double>(idef->feed_hunger));
                        ev.mutations.push_back({pid, kMaxHp, kernel::MutationOp::SET, kernel::PropertyValue(max_hp)});
                        ev.mutations.push_back({pid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(hp)});
                        ev.mutations.push_back({pid, kMaxMana, kernel::MutationOp::SET, kernel::PropertyValue(max_mp)});
                        ev.mutations.push_back({pid, kMana, kernel::MutationOp::SET, kernel::PropertyValue(mp)});
                        ev.mutations.push_back({pid, kHunger, kernel::MutationOp::SET, kernel::PropertyValue(hung)});
                        if (idef->potion_cooldown_ticks > 0) {
                            ev.mutations.push_back({pid, kPotionCooldown, kernel::MutationOp::SET,
                                kernel::PropertyValue(static_cast<core::i64>(idef->potion_cooldown_ticks))});
                        }
                        if (!idef->status_effect.empty()) {
                            ev.mutations.push_back({pid, kStatusEffectsCsv, kernel::MutationOp::SET, kernel::PropertyValue(idef->status_effect)});
                        }
                        EmitAudioCue(snap, shared, "consume", FieldR(snap, pid, kPosX), FieldR(snap, pid, kPosY), FieldR(snap, pid, kPosZ), pid, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "chat") {
                        std::string msg = ReadS(params, "text", "");
                        if (msg.empty()) msg = ReadS(params, "message", "");
                        while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' ')) msg.pop_back();
                        if (msg.empty()) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Chat message must not be empty";
                            return ev;
                        }
                        if (msg.size() > 240u) msg.resize(240u);
                        ev.mutations.push_back({kernel::PersistentIdentity{10}, kRecentChat, kernel::MutationOp::SET,
                            kernel::PropertyValue(pname + ": " + msg)});
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kJoinOrMove, op_rule); rc != core::ErrorCode::SUCCESS) return rc;

                kernel::RuleDefinition tick_rule;
                ConfigureSimulationSnapshot(tick_rule, shared);
                tick_rule.source = {"worldloom.kinematics_vitals.tick", 1, 0x4012ULL};
                tick_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    if (!shared || !shared->catalog || !shared->grid) return ev;
                    const auto& cat = *shared->catalog;
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                    std::vector<kernel::PersistentIdentity> living_players;
                    for (const auto& [eid, _] : snap.entities) {
                        if (FieldS(snap, eid, kClassTag) != "player" || !FieldB(snap, eid, kAlive, true)) continue;
                        living_players.push_back(eid);
                        ApplyDerivedActorStats(snap, cat, eid, ev);
                        const bool surv = (FieldS(snap, eid, kGameMode, "survival") == "survival");
                        const std::int64_t cd = FieldI(snap, eid, kPotionCooldown, 0);
                        const auto status = FieldS(snap, eid, kStatusEffectsCsv);
                        if (cd > 0) {
                            ev.mutations.push_back({eid, kPotionCooldown, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(cd - 1))});
                        }
                        if (cd <= 1 && (status == "regeneration" || status == "potion_sickness")) {
                            ev.mutations.push_back({eid, kStatusEffectsCsv, kernel::MutationOp::SET, kernel::PropertyValue("")});
                        }
                        if (!surv) continue;
                        double hp = FieldR(snap, eid, kHp, 20.0);
                        const double max_hp = FieldR(snap, eid, kMaxHp, 20.0);
                        if (status == "regeneration" && cd > 0 && cd % 5 == 0)
                            hp = (std::min)(max_hp, hp + 1.0);
                        double hunger = FieldR(snap, eid, kHunger, 20.0);
                        double breath = FieldR(snap, eid, kBreath, 10.0);
                        if (cat.hunger_enabled) {
                            // Realistic standing metabolism (~0.002/tick -> >30 min standing before starvation)
                            hunger = (std::max)(0.0, hunger - 0.002);
                            if (hunger >= 16.0 && hp < max_hp) hp = (std::min)(max_hp, hp + 0.15);
                            else if (hunger <= 0.0) hp = (std::max)(0.0, hp - 0.5);
                            ev.mutations.push_back({eid, kHunger, kernel::MutationOp::SET, kernel::PropertyValue(hunger)});
                        }
                        const double px = FieldR(snap, eid, kPosX);
                        const double py = FieldR(snap, eid, kPosY);
                        const double pz = cat.dimensions == 3 ? FieldR(snap, eid, kPosZ) : 0.0;
                        const auto cell = shared->grid->QueryCell(
                            static_cast<std::int32_t>(std::floor(px)),
                            static_cast<std::int32_t>(std::floor(py)),
                            cat.dimensions == 3 ? static_cast<std::int32_t>(std::floor(pz)) : 0);
                        // Real fall damage from 60Hz kinematic landing flush
                        const double fdist = FieldR(snap, eid, kFallDistance, 0.0);
                        if (fdist > 0.0) {
                            if (fdist >= 3.5 && !cell.fluid) {
                                const double raw_fdmg = (fdist - 3.0) * (cat.dimensions == 2 ? 6.0 : 1.5);
                                const double def = static_cast<double>(FieldI(snap, eid, kDefense, 0));
                                const double fdmg = (std::max)(1.0, raw_fdmg - def * 0.25);
                                hp = (std::max)(0.0, hp - fdmg);
                                EmitAudioCue(snap, shared, "hurt", px, py, pz, eid, ev);
                            }
                            ev.mutations.push_back({eid, kFallDistance, kernel::MutationOp::SET, kernel::PropertyValue(0.0)});
                        }
                        if (cell.fluid && cell.fluid_type == 1) {
                            breath = (std::max)(0.0, breath - 0.25);
                            if (breath <= 0.0) hp = (std::max)(0.0, hp - 1.0);
                        } else {
                            breath = (std::min)(10.0, breath + 1.5);
                        }
                        if (cell.hazardous) {
                            hp = (std::max)(0.0, hp - static_cast<double>((std::max<std::uint16_t>)(1u, cell.hazard_damage)));
                        }
                        ev.mutations.push_back({eid, kBreath, kernel::MutationOp::SET, kernel::PropertyValue(breath)});
                        ev.mutations.push_back({eid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(hp)});
                        if (hp <= 0.0) {
                            ev.mutations.push_back({eid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                        }
                    }
                    // Dropped item pickup & expiration
                    for (const auto& [did, _] : snap.entities) {
                        if (FieldS(snap, did, kClassTag) != "dropped_item" || !FieldB(snap, did, kAlive, true)) continue;
                        if (snap.time >= FieldI(snap, did, kExpireTick, 0)) {
                            ev.mutations.push_back({did, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                            continue;
                        }
                        if (snap.time < FieldI(snap, did, kPickupTick, 0)) continue;
                        const double dx0 = FieldR(snap, did, kPosX), dy0 = FieldR(snap, did, kPosY), dz0 = cat.dimensions == 3 ? FieldR(snap, did, kPosZ) : 0.0;
                        for (const auto& pid : living_players) {
                            const double dx = FieldR(snap, pid, kPosX) - dx0;
                            const double dy = FieldR(snap, pid, kPosY) - dy0;
                            const double dz = cat.dimensions == 3 ? (FieldR(snap, pid, kPosZ) - dz0) : 0.0;
                            if (dx * dx + dy * dy + dz * dz <= 1.8 * 1.8) {
                                AppendItemToContainer(snap, cat, pid,
                                    static_cast<std::uint16_t>(FieldI(snap, did, kItemId, 0)),
                                    (std::max<std::int64_t>)(1, FieldI(snap, did, kItemCount, 1)),
                                    static_cast<std::int32_t>(FieldI(snap, did, kItemDurability, 0)),
                                    FieldS(snap, did, kItemPrefix, ""), alloc_id, ev);
                                ev.mutations.push_back({did, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                EmitAudioCue(snap, shared, "pickup", dx0, dy0, dz0, pid, ev);
                                break;
                            }
                        }
                    }
                    return ev;
                };
                return rt.RegisterRuleSet(kTickKinematicsVitals, tick_rule);
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilityKinematicsVitals), std::move(m)));
    }

    // 4. worldloom.model.cellular_circuit.v1 (WorldCapabilityRouter + Wildfire + Fluid Reactions + RGB Circuits)
    if (wanted.contains(std::string(kBuiltinCapabilityCellularCircuit))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilityCellularCircuit),
            {
                {kSignalInteract, {"worldloom.cellular_circuit.signal", 1, 0x4005ULL}},
                {kEnvPolicyPatch, {"worldloom.cellular_circuit.policy", 1, 0x4006ULL}},
                {kTickCellularCircuit, {"worldloom.cellular_circuit.tick_sig", 1, 0x4014ULL}},
                {kTickFluidEnvironment, {"worldloom.cellular_circuit.tick_env", 1, 0x4015ULL}},
            },
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                // Signal interaction (lever/switch/pressure_plate -> propagate 3D signal or 2D RGB wire channels)
                kernel::RuleDefinition sig_rule;
                ConfigureSimulationSnapshot(sig_rule, shared);
                sig_rule.source = {"worldloom.cellular_circuit.signal", 1, 0x4005ULL};
                sig_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params) || !shared || !shared->catalog || !shared->grid) {
                        ev.state = kernel::ActionState::REJECTED;
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const auto x = static_cast<std::int32_t>(ReadI(params, "x", 0));
                    const auto y = static_cast<std::int32_t>(ReadI(params, "y", 0));
                    const auto z = cat.dimensions == 3 ? static_cast<std::int32_t>(ReadI(params, "z", 0)) : 0;
                    const auto channel = static_cast<std::uint32_t>(std::clamp<std::int64_t>(ReadI(params, "channel", 0), 0, 2));

                    StagedSpatialEdits staged(snap, *shared);
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);

                    PulseCircuit(snap, cat, staged, x, y, z, channel, alloc_id, ev);
                    staged.EmitAll(alloc_id, ev);
                    EmitAudioCue(snap, shared, "signal", x + 0.5, y + 0.5, z + 0.5, snap.request.actor, ev);
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kSignalInteract, sig_rule); rc != core::ErrorCode::SUCCESS) return rc;

                // Author live rule policy patch
                kernel::RuleDefinition pol_rule;
                ConfigureSimulationSnapshot(pol_rule, shared);
                pol_rule.source = {"worldloom.cellular_circuit.policy", 1, 0x4006ULL};
                pol_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params)) {
                        ev.state = kernel::ActionState::REJECTED;
                        return ev;
                    }
                    const kernel::PersistentIdentity wpid{10};
                    if (core::Member(params, "gravity_scale") || core::Member(params, "gravity")) {
                        const double g = std::clamp(ReadR(params, "gravity_scale", ReadR(params, "gravity", 1.0)), 0.1, 4.0);
                        ev.mutations.push_back({wpid, kGravityScale, kernel::MutationOp::SET, kernel::PropertyValue(g)});
                    }
                    if (core::Member(params, "day_speed")) {
                        ev.mutations.push_back({wpid, kDaySpeed, kernel::MutationOp::SET,
                            kernel::PropertyValue(std::clamp(ReadR(params, "day_speed", 1.0), 0.0, 20.0))});
                    }
                    if (core::Member(params, "weather")) {
                        ev.mutations.push_back({wpid, kWeather, kernel::MutationOp::SET, kernel::PropertyValue(ReadS(params, "weather", "clear"))});
                    }
                    if (core::Member(params, "fire_spread")) {
                        ev.mutations.push_back({wpid, kFireSpread, kernel::MutationOp::SET, kernel::PropertyValue(ReadB(params, "fire_spread", true))});
                    }
                    if (core::Member(params, "mob_spawn")) {
                        ev.mutations.push_back({wpid, kMobSpawn, kernel::MutationOp::SET, kernel::PropertyValue(ReadB(params, "mob_spawn", true))});
                    }
                    if (const auto* rules=core::Member(params,"residents")) {
                        resident::Policies residents;
                        std::string encoded;
                        ev.state=kernel::ActionState::REJECTED;
                        if (!residents.Read(*rules,ev.reason)) return ev;
                        if (!shared || !shared->catalog) {ev.reason="居民职业清单不可用";return ev;}
                        const auto& roles=shared->catalog->npc_archetypes;
                        for (const auto& rule:std::get<core::Value::Array>(rules->data)) {
                            const auto key=ReadS(rule,"role","");
                            if (std::none_of(roles.begin(),roles.end(),[&](const auto& role){return role.role==key;})) {
                                ev.reason="作品没有声明居民职业 "+key;
                                return ev;
                            }
                        }
                        for (const auto& [id,entity]:snap.entities) {
                            (void)entity;
                            if (FieldS(snap,id,kClassTag)!="npc") continue;
                            const auto* policy=residents.Find(FieldS(snap,id,kSubKind));
                            if (!policy) continue;
                            resident::Decision decision;
                            if (!policy->Decide(ObserveResident(snap,id),FieldS(snap,id,kResidentState),true,decision,ev.reason))
                                return ev;
                        }
                        if (core::SerializeCanonicalJson(*rules,encoded)!=core::JsonError::NONE || encoded.size()>65536) {
                            ev.reason="居民规则超过 64 KiB";
                            return ev;
                        }
                        ev.mutations.push_back({wpid,kResidentPolicy,kernel::MutationOp::SET,kernel::PropertyValue(encoded)});
                    }
                    if (core::Member(params, "pvp_enabled")) {
                        ev.mutations.push_back({wpid, kPvpEnabled, kernel::MutationOp::SET, kernel::PropertyValue(ReadB(params, "pvp_enabled", false))});
                    }
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kEnvPolicyPatch, pol_rule); rc != core::ErrorCode::SUCCESS) return rc;

                // Real Circuit Timer Ticks (periodic signal pulse emission on timer/repeater block entities)
                kernel::RuleDefinition tick_sig;
                ConfigureSimulationSnapshot(tick_sig, shared);
                tick_sig.source = {"worldloom.cellular_circuit.tick_sig", 1, 0x4014ULL};
                tick_sig.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    if (!shared || !shared->catalog || !shared->grid) return ev;
                    const auto& cat = *shared->catalog;
                    StagedSpatialEdits staged(snap, *shared);
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                    for (const auto& [eid, _] : snap.entities) {
                        if (!FieldB(snap, eid, kAlive) || FieldS(snap, eid, kClassTag) != "block_entity") continue;
                        const auto period = FieldI(snap, eid, kSignalTimerPeriod);
                        const bool plate = FieldS(snap, eid, kSubKind) == "pressure_plate";
                        if (!plate && (period <= 0 || snap.time <= 0 || snap.time % period != 0)) continue;
                        const auto x = static_cast<std::int32_t>(FieldI(snap, eid, kCellX));
                        const auto y = static_cast<std::int32_t>(FieldI(snap, eid, kCellY));
                        const auto z = cat.dimensions == 3 ? static_cast<std::int32_t>(FieldI(snap, eid, kCellZ)) : 0;
                        const bool powered = FieldI(snap, eid, kSignalPower) > 0;
                        bool active = !powered;
                        if (plate) {
                            active = std::any_of(snap.entities.begin(), snap.entities.end(), [&](const auto& entry) {
                                const auto id = entry.first;
                                return FieldB(snap, id, kAlive) && FieldS(snap, id, kClassTag) == "player" &&
                                    std::abs(FieldR(snap, id, kPosX) - (x + 0.5)) <= 0.75 &&
                                    std::abs(FieldR(snap, id, kPosY) - (y + 0.5)) <= 1.5 &&
                                    (cat.dimensions != 3 || std::abs(FieldR(snap, id, kPosZ) - (z + 0.5)) <= 0.75);
                            });
                            if (active == powered) continue;
                        }
                        ev.mutations.push_back({eid, kSignalPower, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{active ? 15 : 0})});
                        if (plate && !active) continue;
                        const auto mask = driver::UnpackWireMask(driver::NormalizePackageSignalLight(staged.GetCell(x, y, z, driver::SpatialFieldLayer::LAYER_3)));
                        for (unsigned channel = 0; channel < 3; ++channel) {
                            if (((mask ? mask : 1u) & (1u << channel)) != 0)
                                PulseCircuit(snap, cat, staged, x, y, z, channel, alloc_id, ev);
                        }
                    }
                    staged.EmitAll(alloc_id, ev);
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kTickCellularCircuit, tick_sig); rc != core::ErrorCode::SUCCESS) return rc;

                kernel::RuleDefinition tick_env;
                ConfigureSimulationSnapshot(tick_env, shared);
                tick_env.source = {"worldloom.cellular_circuit.tick_env", 1, 0x4015ULL};
                tick_env.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    if (!shared || !shared->catalog) return ev;
                    driver::WorldDriverContext dctx{};
                    dctx.snapshot = &snap;
                    dctx.execution_tick = static_cast<core::u64>(snap.time);
                    dctx.delta_time = 0.05;
                    driver::WorldPatchBatch batch;
                    static constexpr std::array<std::string_view, 4> kEnvCaps = {
                        driver::CapabilityKeys::kAtmosphereWeather,
                        driver::CapabilityKeys::kCellularFire,
                        driver::CapabilityKeys::kHydrologyFlow,
                        driver::CapabilityKeys::kVoxelFluid,
                    };
                    for (const auto cap : kEnvCaps) {
                        static_cast<void>(shared->capability_router.DispatchCapability(cap, dctx, batch, true));
                    }
                    static_cast<void>(driver::WorldPatchCompactor::Compact(batch));
                    for (const auto& p : batch.Patches()) {
                        const auto mop = (p.op == driver::WorldPatchOp::ADD) ? kernel::MutationOp::ADD : kernel::MutationOp::SET;
                        ev.mutations.push_back({p.entity, p.field_id, mop, p.value});
                    }
                    // Transactional staged wildfire spread/extinguish + 4/6-way fluid reactions + fluid gravity flow
                    if (shared->grid && (!shared->catalog->fluid_reactions.empty() || shared->catalog->fire_cell != 0)) {
                        const auto& cat = *shared->catalog;
                        const bool is_raining = (FieldS(snap, {10}, kWeather, "clear") == "rain" ||
                                                 FieldS(snap, {10}, kWeather, "clear") == "storm");
                        const bool fire_spread = FieldB(snap, {10}, kFireSpread, true);
                        kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                        StagedSpatialEdits staged(snap, *shared);
                        static constexpr int kDirs[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
                        const int ndirs = (cat.dimensions == 3) ? 6 : 4;
                        int spread_budget = 4;
                        int fluid_flow_budget = 8;

                        std::vector<std::array<std::int32_t, 2>> observers;
                        if (cat.simulation_distance > 0) {
                            for (const auto& [id, entity] : snap.entities) {
                                (void)entity;
                                if (FieldS(snap, id, kClassTag) != "player" || !FieldB(snap, id, kAlive)) continue;
                                const auto px = static_cast<std::int32_t>(std::floor(FieldR(snap, id, kPosX) / staged.SizeX()));
                                const auto other = cat.dimensions == 3 ? FieldR(snap, id, kPosZ) / staged.SizeZ() :
                                                                        FieldR(snap, id, kPosY) / staged.SizeY();
                                observers.push_back({px, static_cast<std::int32_t>(std::floor(other))});
                            }
                        }
                        for (const auto& [ckey, _cid] : staged.SnapshotChunks()) {
                            const auto [pcx, pcy, pcz] = ckey;
                            if (!observers.empty() && std::none_of(observers.begin(), observers.end(), [&](const auto& observer) {
                                return std::abs(static_cast<std::int64_t>(pcx) - observer[0]) <= cat.simulation_distance &&
                                       std::abs(static_cast<std::int64_t>(cat.dimensions == 3 ? pcz : pcy) - observer[1]) <= cat.simulation_distance;
                            })) continue;
                            const auto& partition = staged.SimulationPartition({pcx, pcy, pcz}, _cid);
                            if (partition.layers[2].IsAllZero() && (!cat.fire_cell || !partition.layers[0].MayContain(cat.fire_cell))) continue;
                            const std::int32_t sx = staged.SizeX(), sy = staged.SizeY(), sz = staged.SizeZ();
                            const auto read_cell = [&](int x, int y, int z, driver::SpatialFieldLayer layer) {
                                const int lx = x - pcx * sx, ly = y - pcy * sy, lz = z - pcz * sz;
                                if (lx < 0 || ly < 0 || lz < 0 || lx >= sx || ly >= sy || lz >= sz)
                                    return staged.GetCell(x, y, z, layer);
                                const auto index = (static_cast<std::size_t>(lz) * sy + ly) * sx + lx;
                                return partition.layers[static_cast<std::size_t>(layer)].Get(index);
                            };
                            std::size_t index = 0;
                            for (std::int32_t lz = 0; lz < sz; ++lz) {
                                for (std::int32_t ly = 0; ly < sy; ++ly) {
                                    for (std::int32_t lx = 0; lx < sx; ++lx, ++index) {
                                        const std::int32_t wx = pcx * sx + lx;
                                        const std::int32_t wy = pcy * sy + ly;
                                        const std::int32_t wz = pcz * sz + lz;
                                        const auto fg = static_cast<std::uint16_t>(partition.layers[0].Get(index));
                                        if (cat.fire_cell != 0 && fg == cat.fire_cell) {
                                            if (is_raining) {
                                                staged.SetCell(wx, wy, wz, driver::SpatialFieldLayer::LAYER_0, 0);
                                            } else if (fire_spread && spread_budget > 0) {
                                                for (int d = 0; d < ndirs && spread_budget > 0; ++d) {
                                                    const std::int32_t nx = wx + kDirs[d][0], ny = wy + kDirs[d][1], nz = wz + kDirs[d][2];
                                                    const auto nc = static_cast<std::uint16_t>(read_cell(nx, ny, nz, driver::SpatialFieldLayer::LAYER_0));
                                                    const auto* ncd = cat.FindCell(nc);
                                                    if (ncd && ncd->flammable) {
                                                        staged.SetCell(nx, ny, nz, driver::SpatialFieldLayer::LAYER_0, cat.fire_cell);
                                                        --spread_budget;
                                                    }
                                                }
                                            }
                                        }
                                        const auto fl_raw = partition.layers[2].Get(index);
                                        const auto f0 = static_cast<std::uint8_t>((fl_raw >> 8) & 0xFFu);
                                        const auto lvl0 = static_cast<std::uint8_t>(fl_raw & 0xFFu);
                                        if (f0 == 0 || lvl0 == 0) continue;
                                        bool reacted = false;
                                        if (!cat.fluid_reactions.empty()) {
                                            for (int d = 0; d < ndirs && !reacted; ++d) {
                                                const std::int32_t nx = wx + kDirs[d][0], ny = wy + kDirs[d][1], nz = wz + kDirs[d][2];
                                                const auto f1 = static_cast<std::uint8_t>((read_cell(nx, ny, nz, driver::SpatialFieldLayer::LAYER_2) >> 8) & 0xFFu);
                                                if (f1 == 0 || f1 == f0) continue;
                                                for (const auto& fr : cat.fluid_reactions) {
                                                    if ((fr.fluid_a == f0 && fr.fluid_b == f1) || (fr.fluid_a == f1 && fr.fluid_b == f0)) {
                                                        const std::int32_t rx = (f1 == fr.fluid_b) ? nx : wx;
                                                        const std::int32_t ry = (f1 == fr.fluid_b) ? ny : wy;
                                                        const std::int32_t rz = (f1 == fr.fluid_b) ? nz : wz;
                                                        staged.SetCell(rx, ry, rz, driver::SpatialFieldLayer::LAYER_0, fr.product_cell);
                                                        staged.SetCell(rx, ry, rz, driver::SpatialFieldLayer::LAYER_2, 0);
                                                        reacted = true;
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                        // Bounded downward voxel fluid flow
                                        if (!reacted && fluid_flow_budget > 0 && lvl0 > 64u) {
                                            const std::int32_t dy_down = (cat.dimensions == 3) ? -1 : 1;
                                            const std::int32_t by = wy + dy_down;
                                            const auto below_fg = static_cast<std::uint16_t>(read_cell(wx, by, wz, driver::SpatialFieldLayer::LAYER_0));
                                            const auto below_fl = read_cell(wx, by, wz, driver::SpatialFieldLayer::LAYER_2);
                                            if (below_fg == 0 && (below_fl & 0xFFu) == 0u) {
                                                const std::uint8_t child_lvl = static_cast<std::uint8_t>(lvl0 - 32u);
                                                const std::uint16_t fluid_cell = (f0 == 1u) ? cat.water_cell : (f0 == 2u ? cat.lava_cell : 0u);
                                                if (fluid_cell != 0) staged.SetCell(wx, by, wz, driver::SpatialFieldLayer::LAYER_0, fluid_cell);
                                                staged.SetCell(wx, by, wz, driver::SpatialFieldLayer::LAYER_2, driver::PackFluidCell(f0, child_lvl));
                                                --fluid_flow_budget;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        staged.EmitAll(alloc_id, ev);
                    }
                    return ev;
                };
                return rt.RegisterRuleSet(kTickFluidEnvironment, tick_env);
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilityCellularCircuit), std::move(m)));
    }

    // 5. worldloom.model.container_craft_economy.v1 (Chests, Crafting, Furnace StartLongAction, Shimmer, Economy)
    if (wanted.contains(std::string(kBuiltinCapabilityContainerCraftEconomy))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilityContainerCraftEconomy),
            {
                {kContainerCraft, {"worldloom.container_craft.op", 1, 0x4003ULL}},
                {kEconomyTrade, {"worldloom.economy_trade.op", 1, 0x4004ULL}},
                {kTickContainerCraft, {"worldloom.container_craft.tick", 1, 0x4013ULL}},
            },
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition craft_rule;
                ConfigureSimulationSnapshot(craft_rule, shared);
                craft_rule.source = {"worldloom.container_craft.op", 1, 0x4003ULL};
                craft_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params) || !shared || !shared->catalog) {
                        ev.state = kernel::ActionState::REJECTED;
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const std::string op = ReadS(params, "op", "craft");
                    const std::string pname = ReadS(params, "player", "");
                    kernel::PersistentIdentity actor = pname.empty()
                        ? snap.request.actor
                        : FindEntityByClassAndName(snap, "player", pname);
                    if (!actor.IsValid()) actor = snap.request.actor;
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);

                    if (op == "creative_pick") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id"));
                        const auto* item = cat.FindItem(item_id);
                        if (FieldS(snap, actor, kGameMode) != "creative" || !item_id || !item) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Creative mode and a registered item are required"; return ev;
                        }
                        AppendItemToContainer(snap, cat, actor, item_id, 1, item->max_durability, "", alloc_id, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "craft") {
                        const std::string rid = ReadS(params, "recipe_id", "");
                        const auto* rdef = cat.FindRecipe(rid);
                        if (!rdef) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Unknown recipe"; return ev; }
                        const bool creative = (FieldS(snap, actor, kGameMode, "survival") == "creative");
                        // Enforce crafting station proximity when recipe requires a specific station_cell
                        if (rdef->station_cell != 0 && !creative && actor.value != 10 && shared->grid && shared->grid->IsSpatial()) {
                            StagedSpatialEdits staged_ro(snap, *shared);
                            const auto px = static_cast<std::int32_t>(std::floor(FieldR(snap, actor, kPosX)));
                            const auto py = static_cast<std::int32_t>(std::floor(FieldR(snap, actor, kPosY)));
                            const auto pz = cat.dimensions == 3 ? static_cast<std::int32_t>(std::floor(FieldR(snap, actor, kPosZ))) : 0;
                            bool station_found = false;
                            const std::int32_t rad = 5;
                            for (std::int32_t dx = -rad; dx <= rad && !station_found; ++dx) {
                                for (std::int32_t dy = -rad; dy <= rad && !station_found; ++dy) {
                                    for (std::int32_t dz = (cat.dimensions == 3 ? -rad : 0); dz <= (cat.dimensions == 3 ? rad : 0) && !station_found; ++dz) {
                                        if (staged_ro.GetCell(px + dx, py + dy, pz + dz, driver::SpatialFieldLayer::LAYER_0) == rdef->station_cell) {
                                            station_found = true;
                                        }
                                    }
                                }
                            }
                            if (!station_found) {
                                const auto* sc = cat.FindCell(rdef->station_cell);
                                ev.state = kernel::ActionState::REJECTED;
                                ev.reason = "Missing nearby crafting station: " + (sc ? sc->name : std::to_string(rdef->station_cell));
                                return ev;
                            }
                        }
                        // Verify all inputs exist in actor container
                        const auto bag = ListContainerItems(snap, actor, kRelContains);
                        std::map<std::uint16_t, std::int64_t> avail;
                        for (const auto& bi : bag) avail[bi.item_id] += bi.count;
                        for (const auto& [req_id, req_cnt] : rdef->inputs) {
                            if (avail[req_id] < req_cnt) {
                                ev.state = kernel::ActionState::REJECTED;
                                ev.reason = "Insufficient crafting ingredients";
                                return ev;
                            }
                        }
                        // Consume inputs
                        for (const auto& [req_id, req_cnt] : rdef->inputs) {
                            std::int64_t rem = req_cnt;
                            for (const auto& bi : bag) {
                                if (bi.item_id != req_id || rem <= 0) continue;
                                const std::int64_t take = (std::min)(bi.count, rem);
                                rem -= take;
                                if (bi.count == take) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - take))});
                                }
                            }
                        }
                        const auto* odef = cat.FindItem(rdef->output_item);
                        AppendItemToContainer(snap, cat, actor, rdef->output_item, rdef->output_count,
                            odef ? odef->max_durability : 0, "", alloc_id, ev);
                        EmitAudioCue(snap, shared, "craft", FieldR(snap, actor, kPosX), FieldR(snap, actor, kPosY), FieldR(snap, actor, kPosZ), actor, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    if (op == "equip" || op == "unequip") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const auto src_rel = (op == "equip") ? kRelContains : kRelEquipped;
                        const auto dst_rel = (op == "equip") ? kRelEquipped : kRelContains;
                        const auto* item = cat.FindItem(item_id);
                        if (op == "equip" && (!item || (item->category != "armor" && item->category != "accessory" &&
                            item->category != "tool" && item->category != "utility" && item->category != "weapon" &&
                            item->category != "melee" && item->category != "ranged" && item->category != "magic" && item->category != "summon"))) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Item cannot be equipped"; return ev;
                        }
                        const auto destination = ListContainerItems(snap, actor, dst_rel);
                        const auto occupied = [&](std::int64_t slot) {
                            return std::any_of(destination.begin(), destination.end(), [&](const auto& entry) { return entry.slot == slot; });
                        };
                        auto slot = ReadI(params, "slot", -1);
                        if (slot < 0) { slot = 0; while (occupied(slot)) ++slot; }
                        if (occupied(slot) || (op == "equip" && slot >= FieldI(snap, actor, kEquipSlots))) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "No free slot at destination"; return ev;
                        }
                        for (const auto& bi : ListContainerItems(snap, actor, src_rel)) {
                            if (bi.item_id == item_id) {
                                if (op == "equip" && bi.count > 1) {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET, kernel::PropertyValue(bi.count - 1)});
                                    AppendItemToContainer(snap, cat, actor, item_id, 1, static_cast<std::int32_t>(bi.durability),
                                        bi.prefix, alloc_id, ev, dst_rel, slot);
                                } else {
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                    kernel::RelationFactSpec nspec;
                                    nspec.type = dst_rel;
                                    nspec.endpoints = {{kRoleSrc, actor}, {kRoleDst, bi.item_entity}};
                                    nspec.attributes[1u] = kernel::PropertyValue(slot);
                                    nspec.begin = snap.time;
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CREATE, {}, std::move(nspec)});
                                }
                                ApplyDerivedActorStats(snap, cat, actor, ev, &bi, op == "equip");
                                ev.state = kernel::ActionState::COMPLETED;
                                return ev;
                            }
                        }
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Item not found for equip/unequip";
                        return ev;
                    }

                    if (op == "drop") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const std::int64_t count = (std::max<std::int64_t>)(1, ReadI(params, "count", 1));
                        for (const auto& bi : ListContainerItems(snap, actor, kRelContains)) {
                            if (bi.item_id == item_id && bi.count >= count) {
                                if (bi.count == count) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - count))});
                                }
                                const auto* idef = cat.FindItem(item_id);
                                const kernel::PersistentIdentity dpid = alloc_id;
                                alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                                kernel::EntityCreation drop;
                                drop.identity = dpid;
                                drop.fields[kClassTag] = kernel::PropertyValue(std::string("dropped_item"));
                                drop.fields[kAlive] = kernel::PropertyValue(true);
                                drop.fields[kName] = kernel::PropertyValue(idef ? idef->name : ("item_" + std::to_string(item_id)));
                                drop.fields[kItemId] = kernel::PropertyValue(static_cast<core::i64>(item_id));
                                drop.fields[kItemCount] = kernel::PropertyValue(static_cast<core::i64>(count));
                                drop.fields[kItemDurability] = kernel::PropertyValue(static_cast<core::i64>(bi.durability));
                                drop.fields[kItemPrefix] = kernel::PropertyValue(bi.prefix);
                                drop.fields[kPosX] = kernel::PropertyValue(FieldR(snap, actor, kPosX) + 1.2);
                                drop.fields[kPosY] = kernel::PropertyValue(FieldR(snap, actor, kPosY));
                                drop.fields[kPosZ] = kernel::PropertyValue(cat.dimensions == 3 ? FieldR(snap, actor, kPosZ) : 0.0);
                                drop.fields[kPickupTick] = kernel::PropertyValue(static_cast<core::i64>(snap.time + 15));
                                drop.fields[kExpireTick] = kernel::PropertyValue(static_cast<core::i64>(snap.time + 1200));
                                PushCompleteEntityCreation(*shared->catalog, ev, std::move(drop));
                                EmitAudioCue(snap, shared, "drop", FieldR(snap, actor, kPosX), FieldR(snap, actor, kPosY), FieldR(snap, actor, kPosZ), actor, ev);
                                ev.state = kernel::ActionState::COMPLETED;
                                return ev;
                            }
                        }
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Item not found in inventory to drop";
                        return ev;
                    }

                    if (op == "chest_store" || op == "chest_take") {
                        const auto chest = ResolveBlockContainer(snap, params, actor, cat.dimensions == 3, false);
                        if (!chest.IsValid()) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Container missing or out of reach"; return ev; }
                        if (op == "chest_store" && FieldS(snap, chest, kSubKind) == "furnace") {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Load the furnace with an input and fuel"; return ev;
                        }
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const std::int64_t count = (std::max<std::int64_t>)(1, ReadI(params, "count", 1));
                        const kernel::PersistentIdentity src = (op == "chest_store") ? actor : chest;
                        const kernel::PersistentIdentity dst = (op == "chest_store") ? chest : actor;
                        for (const auto& bi : ListContainerItems(snap, src, kRelContains)) {
                            if (bi.item_id == item_id && bi.count >= count) {
                                if (bi.count == count) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - count))});
                                }
                                AppendItemToContainer(snap, cat, dst, item_id, count, static_cast<std::int32_t>(bi.durability), bi.prefix, alloc_id, ev);
                                ev.state = kernel::ActionState::COMPLETED;
                                return ev;
                            }
                        }
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Insufficient item count for container transfer";
                        return ev;
                    }

                    if (op == "furnace_load" || op == "furnace_cancel" || op == "smelt") {
                        const auto furnace = ResolveBlockContainer(snap, params, actor, cat.dimensions == 3, true);
                        if (!furnace.IsValid()) { ev.state = kernel::ActionState::REJECTED; ev.reason = "No furnace nearby; place a furnace first"; return ev; }
                        if (op == "furnace_cancel") {
                            for (const auto& inside : ListContainerItems(snap, furnace, kRelContains)) {
                                AppendItemToContainer(snap, cat, actor, inside.item_id, inside.count, 0, inside.prefix, alloc_id, ev);
                                ev.mutations.push_back({inside.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, inside.rel_id, {}});
                            }
                            ev.mutations.push_back({furnace, kSmeltProgress, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{0})});
                            ev.mutations.push_back({furnace, kFuelTicks, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{0})});
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        auto input_id = static_cast<std::uint16_t>(ReadI(params, "input_item", 0));
                        auto fuel_id = static_cast<std::uint16_t>(ReadI(params, "fuel_item", 0));
                        if (input_id == 0) {
                            const std::string srid = ReadS(params, "recipe_id", "");
                            for (const auto& sr : cat.smelt_recipes) {
                                if (sr.id == srid) { input_id = sr.input_item; break; }
                            }
                        }
                        const auto bag = ListContainerItems(snap, actor, kRelContains);
                        if (fuel_id == 0) {
                            for (const auto& bi : bag) {
                                if (bi.count > 0 && cat.FindFuel(bi.item_id) != nullptr) {
                                    fuel_id = bi.item_id;
                                    break;
                                }
                            }
                        }
                        const auto* smelt = cat.FindSmeltByInput(input_id);
                        const auto* fuel = cat.FindFuel(fuel_id);
                        if (!smelt || !fuel) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Invalid smelt input or missing fuel in inventory"; return ev; }
                        const auto remaining_fuel = FieldI(snap, furnace, kFuelTicks);
                        if (remaining_fuel > (std::numeric_limits<core::i64>::max)() - fuel->burn_ticks) {
                            ev.state = kernel::ActionState::REJECTED; ev.reason = "Furnace fuel capacity reached"; return ev;
                        }

                        // Anti-Cheat: strictly consume 1 input_item & 1 fuel_item from actor inventory (unless creative/authority)
                        const bool creative = (FieldS(snap, actor, kGameMode, "survival") == "creative");
                        if (!creative && actor.value != 10) {
                            std::map<std::uint16_t, std::int64_t> need;
                            need[input_id] += 1;
                            need[fuel_id] += 1;
                            std::map<std::uint16_t, std::int64_t> have;
                            for (const auto& bi : bag) have[bi.item_id] += bi.count;
                            for (const auto& [nid, ncnt] : need) {
                                if (have[nid] < ncnt) {
                                    ev.state = kernel::ActionState::REJECTED;
                                    ev.reason = "Insufficient smelt input or fuel in inventory";
                                    return ev;
                                }
                            }
                            for (const auto& [nid, ncnt] : need) {
                                std::int64_t rem = ncnt;
                                for (const auto& bi : bag) {
                                    if (bi.item_id != nid || rem <= 0) continue;
                                    const std::int64_t take = (std::min)(bi.count, rem);
                                    rem -= take;
                                    if (bi.count == take) {
                                        ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                        ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                    } else {
                                        ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                            kernel::PropertyValue(static_cast<core::i64>(bi.count - take))});
                                    }
                                }
                            }
                        }
                        AppendItemToContainer(snap, cat, furnace, input_id, 1, 0, "", alloc_id, ev, kRelContains, 0);
                        const auto fuel_ticks = kernel::PropertyValue(static_cast<core::i64>(remaining_fuel + fuel->burn_ticks));
                        ev.mutations.push_back({furnace, kFuelTicks, kernel::MutationOp::SET, fuel_ticks});
                        ev.mutations.push_back({furnace, kFuelMax, kernel::MutationOp::SET, fuel_ticks});
                        if (snap.request.requested_state == kernel::ActionState::RUNNING || snap.request.action_id != 0) {
                            ev.state = kernel::ActionState::RUNNING;
                        } else {
                            ev.state = kernel::ActionState::COMPLETED;
                        }
                        return ev;
                    }

                    if (op == "shimmer_transmute") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const GenericTransmuteDef* match = nullptr;
                        for (const auto& t : cat.shimmer_transmutations) {
                            if (t.input_item == item_id) { match = &t; break; }
                        }
                        if (!match) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Item cannot be transmuted"; return ev; }
                        StagedSpatialEdits terrain(snap, *shared);
                        const auto x = static_cast<std::int32_t>(std::floor(FieldR(snap, actor, kPosX)));
                        const auto y = static_cast<std::int32_t>(std::floor(FieldR(snap, actor, kPosY)));
                        const auto z = cat.dimensions == 3 ? static_cast<std::int32_t>(std::floor(FieldR(snap, actor, kPosZ))) : 0;
                        const auto shimmer_at = [&](int dx, int dy, int dz) {
                            const auto fluid = terrain.GetCell(x + dx, y + dy, z + dz, driver::SpatialFieldLayer::LAYER_2);
                            return driver::UnpackFluidId(fluid) == 4 && driver::UnpackFluidLevel(fluid) > 0;
                        };
                        if (!(shimmer_at(0, 0, 0) || shimmer_at(0, 1, 0) || shimmer_at(0, -1, 0) ||
                              shimmer_at(1, 0, 0) || shimmer_at(-1, 0, 0) ||
                              (cat.dimensions == 3 && (shimmer_at(0, 0, -1) || shimmer_at(0, 0, 1))))) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Shimmer transmutation requires contact with shimmer";
                            return ev;
                        }
                        for (const auto& bi : ListContainerItems(snap, actor, kRelContains)) {
                            if (bi.item_id == item_id && bi.count > 0) {
                                if (bi.count == 1) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - 1))});
                                }
                                AppendItemToContainer(snap, cat, actor, match->output_item, match->output_count, 0, "", alloc_id, ev);
                                EmitAudioCue(snap, shared, "shimmer", FieldR(snap, actor, kPosX), FieldR(snap, actor, kPosY), FieldR(snap, actor, kPosZ), actor, ev);
                                ev.state = kernel::ActionState::COMPLETED;
                                return ev;
                            }
                        }
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Item not in inventory for shimmer transmutation";
                        return ev;
                    }

                    ev.state = kernel::ActionState::REJECTED;
                    ev.reason = "Unsupported container_craft op";
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kContainerCraft, craft_rule); rc != core::ErrorCode::SUCCESS) return rc;

                // Multi-coin economy (buy, sell, heal, reforge modulated by NPC happiness)
                kernel::RuleDefinition econ_rule;
                ConfigureSimulationSnapshot(econ_rule, shared);
                econ_rule.source = {"worldloom.economy_trade.op", 1, 0x4004ULL};
                econ_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params) || !shared || !shared->catalog) {
                        ev.state = kernel::ActionState::REJECTED;
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const std::string op = ReadS(params, "op", "buy");
                    const std::string pname = ReadS(params, "player", "");
                    kernel::PersistentIdentity actor = pname.empty() ? snap.request.actor : FindEntityByClassAndName(snap, "player", pname);
                    if (!actor.IsValid()) actor = snap.request.actor;
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                    const std::int64_t wallet = FieldI(snap, actor, kCurrencyCopper, 0);

                    double price_mult = 1.0;
                    const std::string npc_role = ReadS(params, "npc_role", "");
                    for (const auto& [eid, _] : snap.entities) {
                        if (FieldS(snap, eid, kClassTag) == "npc" && FieldS(snap, eid, kSubKind) == npc_role) {
                            price_mult = std::clamp(2.0 - FieldR(snap, eid, kHappiness, 1.0), 0.75, 1.40);
                            break;
                        }
                    }

                    if (op == "buy") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const std::int64_t count = (std::max<std::int64_t>)(1, ReadI(params, "count", 1));
                        const auto* idef = cat.FindItem(item_id);
                        if (!idef) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Unknown shop item"; return ev; }
                        // Anti-Cheat: enforce NPC shop whitelist & awakened_mode unlock gate
                        const bool awakened = FieldB(snap, {10}, kAwakenedMode, false);
                        std::int64_t catalog_price = 0;
                        bool in_shop = false;
                        for (const auto& arch : cat.npc_archetypes) {
                            if (!npc_role.empty() && arch.role != npc_role) continue;
                            for (const auto& si : arch.shop_items) {
                                if (si.first == item_id) { catalog_price = si.second; in_shop = true; break; }
                            }
                            if (!in_shop && awakened) {
                                for (const auto& si : arch.awakened_shop_items) {
                                    if (si.first == item_id) { catalog_price = si.second; in_shop = true; break; }
                                }
                            }
                            if (in_shop) break;
                        }
                        if (!in_shop || catalog_price <= 0) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Item is not available for purchase in NPC shops";
                            return ev;
                        }
                        const std::int64_t cost = (std::max<std::int64_t>)(1, static_cast<std::int64_t>(std::round(static_cast<double>(catalog_price * count) * price_mult)));
                        if (wallet < cost) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Insufficient currency"; return ev; }
                        ev.mutations.push_back({actor, kCurrencyCopper, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(wallet - cost))});
                        AppendItemToContainer(snap, cat, actor, item_id, count, idef->max_durability, "", alloc_id, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "sell") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const std::int64_t count = (std::max<std::int64_t>)(1, ReadI(params, "count", 1));
                        const auto* idef = cat.FindItem(item_id);
                        if (!idef) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Unknown item to sell"; return ev; }
                        for (const auto& bi : ListContainerItems(snap, actor, kRelContains)) {
                            if (bi.item_id == item_id && bi.count >= count) {
                                if (bi.count == count) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - count))});
                                }
                                const std::int64_t unit_val = (std::max<std::int64_t>)(5, idef->price_copper / 2);
                                const std::int64_t payout = (std::max<std::int64_t>)(1, static_cast<std::int64_t>(std::round(static_cast<double>(unit_val * count) * (2.0 - price_mult))));
                                ev.mutations.push_back({actor, kCurrencyCopper, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(wallet + payout))});
                                ev.state = kernel::ActionState::COMPLETED;
                                return ev;
                            }
                        }
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Item not found in inventory to sell";
                        return ev;
                    }
                    if (op == "heal") {
                        const std::int64_t cost = static_cast<std::int64_t>(std::round(300.0 * price_mult));
                        if (wallet < cost) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Insufficient currency for heal"; return ev; }
                        ev.mutations.push_back({actor, kCurrencyCopper, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(wallet - cost))});
                        ev.mutations.push_back({actor, kHp, kernel::MutationOp::SET, kernel::PropertyValue(FieldR(snap, actor, kMaxHp, 100.0))});
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }
                    if (op == "reforge") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        if (cat.prefixes.empty()) { ev.state = kernel::ActionState::REJECTED; ev.reason = "No prefixes configured"; return ev; }
                        const auto& next_pref = cat.prefixes[static_cast<std::size_t>(snap.time + snap.revision) % cat.prefixes.size()];
                        const std::int64_t cost = static_cast<std::int64_t>(std::round(static_cast<double>(next_pref.reforge_cost_copper) * price_mult));
                        if (wallet < cost) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Insufficient currency for reforge"; return ev; }
                        for (const auto& bi : ListContainerItems(snap, actor, kRelContains)) {
                            if (bi.item_id == item_id) {
                                ev.mutations.push_back({actor, kCurrencyCopper, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(wallet - cost))});
                                ev.mutations.push_back({bi.item_entity, kItemPrefix, kernel::MutationOp::SET, kernel::PropertyValue(next_pref.id)});
                                ev.state = kernel::ActionState::COMPLETED;
                                return ev;
                            }
                        }
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Item not found for reforge";
                        return ev;
                    }
                    ev.state = kernel::ActionState::REJECTED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kEconomyTrade, econ_rule); rc != core::ErrorCode::SUCCESS) return rc;

                // Tick furnaces (advance smelt progress, burn fuel, produce outputs)
                kernel::RuleDefinition tick_craft;
                ConfigureSimulationSnapshot(tick_craft, shared);
                tick_craft.source = {"worldloom.container_craft.tick", 1, 0x4013ULL};
                tick_craft.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    if (!shared || !shared->catalog) return ev;
                    const auto& cat = *shared->catalog;
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                    for (const auto& [eid, _] : snap.entities) {
                        if (!FieldB(snap, eid, kAlive, true) || FieldS(snap, eid, kSubKind) != "furnace") continue;
                        const std::int64_t fuel = FieldI(snap, eid, kFuelTicks, 0);
                        const std::int64_t prog = FieldI(snap, eid, kSmeltProgress, 0);
                        if (fuel <= 0) continue;
                        ev.mutations.push_back({eid, kFuelTicks, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(fuel - 1))});
                        const auto items = ListContainerItems(snap, eid, kRelContains);
                        for (const auto& inside : items) {
                            if (inside.slot != 0) continue;
                            const auto* smelt = cat.FindSmeltByInput(inside.item_id);
                            if (!smelt) continue;
                            if (prog + 1 >= smelt->cook_ticks) {
                                if (inside.count == 1) {
                                    ev.mutations.push_back({inside.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, inside.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({inside.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(inside.count - 1))});
                                }
                                AppendItemToContainer(snap, cat, eid, smelt->output_item, smelt->output_count, 0, "", alloc_id, ev, kRelContains, 2);
                                ev.mutations.push_back({eid, kSmeltProgress, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{0})});
                            } else {
                                ev.mutations.push_back({eid, kSmeltProgress, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(prog + 1))});
                            }
                            break;
                        }
                    }
                    return ev;
                };
                return rt.RegisterRuleSet(kTickContainerCraft, tick_craft);
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilityContainerCraftEconomy), std::move(m)));
    }

    // 6. worldloom.model.ecology_cognition.v1 (Boids + NavMesh + Frustum/LOS + Hysteresis + Drives/Belief/Memory/GOAP + Housing + MSNT)
    if (wanted.contains(std::string(kBuiltinCapabilityEcologyCognition))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilityEcologyCognition),
            {
                {kSocialInteract, {"worldloom.ecology_cognition.social", 1, 0x4007ULL}},
                {kTickEcologyCognition, {"worldloom.ecology_cognition.tick", 1, 0x4016ULL}},
            },
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition social;
                ConfigureSimulationSnapshot(social, shared);
                social.source = {"worldloom.ecology_cognition.social", 1, 0x4007ULL};
                social.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params)) { ev.state = kernel::ActionState::REJECTED; return ev; }
                    const std::string op = ReadS(params, "op", "");
                    const std::string npc_role = ReadS(params, "npc_role", "");
                    const std::string kind = ReadS(params, "kind", op == "npc_talk" ? "talk" : "gift");
                    const auto explicit_tid = static_cast<std::uint64_t>(ReadI(params, "target_entity_id",
                        snap.request.target.IsValid() ? static_cast<std::int64_t>(snap.request.target.value) : 0));

                    kernel::PersistentIdentity target_npc{};
                    if (explicit_tid != 0 && snap.HasEntity(kernel::PersistentIdentity{explicit_tid}) &&
                        FieldS(snap, kernel::PersistentIdentity{explicit_tid}, kClassTag) == "npc") {
                        target_npc = kernel::PersistentIdentity{explicit_tid};
                    } else if (explicit_tid==0 && !npc_role.empty()) {
                        for (const auto& [eid, _] : snap.entities) {
                            if (FieldS(snap, eid, kClassTag) == "npc" &&
                                FieldS(snap,eid,kSubKind)==npc_role && FieldB(snap,eid,kAlive,true)) {
                                if (target_npc.IsValid()) {
                                    ev.state=kernel::ActionState::REJECTED;
                                    ev.reason="有多名同职业居民，请指定交互对象";
                                    return ev;
                                }
                                target_npc=eid;
                            }
                        }
                    }
                    if (!target_npc.IsValid() || !FieldB(snap,target_npc,kAlive,true)) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Target NPC not found";
                        return ev;
                    }
                    if (kind!="gift" && kind!="talk" && kind!="attack") {
                        ev.state=kernel::ActionState::REJECTED;
                        ev.reason="未定义的居民交互";
                        return ev;
                    }
                    const std::int64_t delta = (kind == "attack") ? -25 : (kind == "gift" ? 15 : 5);
                    const std::int64_t trust = std::clamp<std::int64_t>(FieldI(snap, target_npc, kTrustScore, 0) + delta, -100, 100);
                    const double comfort = !shared->catalog->enclosure_housing_enabled ? 1.0 : (FieldB(snap, target_npc, kHomeValid) ? 1.1 : 0.9);
                    const double hap = std::clamp(comfort + static_cast<double>(trust) * 0.004, 0.5, 1.5);

                    narrative::DynamicAgentMemoryStore mem;
                    const std::string prev_mem = FieldS(snap, target_npc, kMemoriesJson, "");
                    if (!prev_mem.empty() && !mem.DeserializeFromJson(prev_mem)) {
                        ev.state=kernel::ActionState::REJECTED;
                        ev.reason="无法读取居民经历";
                        return ev;
                    }
                    const std::string npc_name = FieldS(snap, target_npc, kName, "NPC");
                    const std::string npc_sub=FieldS(snap,target_npc,kSubKind);
                    const auto player_name=FieldS(snap,snap.request.actor,kName,std::to_string(snap.request.actor.value));
                    narrative::EpisodicMemoryRecord ep{};
                    ep.memory_id = static_cast<core::u64>(snap.revision)+1u;
                    ep.timestamp = snap.time;
                    ep.significance = kind == "attack" ? 0.9f : 0.6f;
                    ep.primary_actor = snap.request.actor;
                    ep.summary = player_name + " interacted (" + kind + ") with " + npc_name;
                    if (mem.InsertMemory(std::move(ep))==SIZE_MAX) {
                        ev.state=kernel::ActionState::REJECTED;
                        ev.reason="没有可写入的居民记忆位置";
                        return ev;
                    }

                    ev.mutations.push_back({target_npc, kTrustScore, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(trust))});
                    ev.mutations.push_back({target_npc, kHappiness, kernel::MutationOp::SET, kernel::PropertyValue(hap)});
                    ev.mutations.push_back({target_npc, kMemoriesJson, kernel::MutationOp::SET, kernel::PropertyValue(mem.SerializeToJson())});

                    if (kind=="talk") {
                        resident::Policies residents;
                        if (!residents.Load(FieldS(snap,{10},kResidentPolicy),ev.reason)) {
                            ev.state=kernel::ActionState::REJECTED;
                            return ev;
                        }
                        if (const auto* policy=residents.Find(npc_sub)) {
                            resident::Decision response;
                            auto observed=ObserveResident(snap,target_npc);
                            observed.trust=trust;
                            if (!policy->Decide(observed,FieldS(snap,target_npc,kResidentState),true,response,ev.reason)) {
                                ev.state=kernel::ActionState::REJECTED;
                                return ev;
                            }
                            if (!response.reply.empty()) ev.mutations.push_back({kernel::PersistentIdentity{10},
                                kRecentChat,kernel::MutationOp::SET,kernel::PropertyValue("["+npc_name+"] "+response.reply)});
                        }
                    }
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kSocialInteract, social); rc != core::ErrorCode::SUCCESS) return rc;

                kernel::RuleDefinition tick_eco;
                ConfigureSimulationSnapshot(tick_eco, shared);
                tick_eco.source = {"worldloom.ecology_cognition.tick", 1, 0x4016ULL};
                tick_eco.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    if (!shared || !shared->catalog) return ev;
                    const auto& cat = *shared->catalog;

                    // 1) Boids & Terrain-sampled NavMesh via WorldCapabilityRouter + WorldPatchCompactor
                    driver::WorldDriverContext dctx{};
                    dctx.snapshot = &snap;
                    dctx.execution_tick = static_cast<core::u64>(snap.time);
                    dctx.delta_time = 0.05;
                    driver::WorldPatchBatch batch;
                    static_cast<void>(shared->capability_router.DispatchCapability(driver::CapabilityKeys::kBoidsFlocking, dctx, batch, true));
                    static_cast<void>(shared->capability_router.DispatchCapability(driver::CapabilityKeys::kDynamicNavmesh, dctx, batch, true));
                    static_cast<void>(driver::WorldPatchCompactor::Compact(batch));
                    for (const auto& p : batch.Patches()) {
                        const auto mop = (p.op == driver::WorldPatchOp::ADD) ? kernel::MutationOp::ADD : kernel::MutationOp::SET;
                        ev.mutations.push_back({p.entity, p.field_id, mop, p.value});
                    }

                    const auto homes = AssignTownHousing(snap, *shared);
                    resident::Policies residents;
                    if (!residents.Load(FieldS(snap,{10},kResidentPolicy),ev.reason)) {
                        ev.state=kernel::ActionState::REJECTED;
                        return ev;
                    }
                    std::vector<kernel::PersistentIdentity> living_players;
                    std::size_t alive_mob_count = 0;
                    for (const auto& [eid, _] : snap.entities) {
                        if (!FieldB(snap, eid, kAlive, true)) continue;
                        const std::string tag = FieldS(snap, eid, kClassTag);
                        if (tag == "player") living_players.push_back(eid);
                        else if (tag == "mob") ++alive_mob_count;
                    }

                    const double day_time = FieldR(snap, {10}, kDayTime, 0.25);
                    const bool is_night = (day_time < 0.22 || day_time > 0.78);
                    const bool is_3d = (cat.dimensions == 3);

                    for (const auto& [eid, _] : snap.entities) {
                        if (!FieldB(snap, eid, kAlive, true)) continue;
                        const std::string tag = FieldS(snap, eid, kClassTag);
                        if (tag == "npc") {
                            const auto* policy=residents.Find(FieldS(snap,eid,kSubKind));
                            if (policy) {
                                resident::Decision decision;
                                auto observed=ObserveResident(snap,eid);
                                if (cat.enclosure_housing_enabled) observed.housed=homes.contains(eid);
                                if (!policy->Decide(observed,FieldS(snap,eid,kResidentState),false,decision,ev.reason)) {
                                    ev.state=kernel::ActionState::REJECTED;
                                    return ev;
                                }
                                if (decision.due) {
                                    std::string saved;
                                    if (core::SerializeCanonicalJson(decision.state,saved)!=core::JsonError::NONE) {
                                        ev.state=kernel::ActionState::REJECTED;
                                        ev.reason="无法保存居民决策";
                                        return ev;
                                    }
                                    ev.mutations.push_back({eid,kTopGoal,kernel::MutationOp::SET,kernel::PropertyValue(decision.goal)});
                                    ev.mutations.push_back({eid,kActivePlanCsv,kernel::MutationOp::SET,kernel::PropertyValue(decision.plan)});
                                    ev.mutations.push_back({eid,kResidentState,kernel::MutationOp::SET,kernel::PropertyValue(saved)});
                                }
                            } else {
                                for (auto key:{kTopGoal,kActivePlanCsv,kResidentState})
                                    if (!FieldS(snap,eid,key).empty())
                                        ev.mutations.push_back({eid,key,kernel::MutationOp::SET,kernel::PropertyValue(std::string{})});
                            }
                            narrative::EpistemicBeliefStore beliefs;
                            const std::string prev_bel = FieldS(snap, eid, kBeliefsJson, "");
                            if (!prev_bel.empty() && !beliefs.DeserializeFromJson(prev_bel)) {
                                ev.state=kernel::ActionState::REJECTED;
                                ev.reason="无法读取居民认知";
                                return ev;
                            }
                            (void)beliefs.FuseObservation(
                                kernel::PersistentIdentity{10}, kDayTime,
                                kernel::PropertyValue(day_time),
                                0.9f, 1.0f, snap.time, 1.0, eid, 0u, true);

                            if (cat.enclosure_housing_enabled) {
                                const auto home = homes.find(eid);
                                const bool housed = home != homes.end();
                                const bool moved_in = housed && (!FieldB(snap, eid, kHomeValid) ||
                                    FieldR(snap, eid, kSpawnX) != home->second.first + 0.5 || FieldR(snap, eid, kSpawnY) != home->second.second + 0.5);
                                if (moved_in) {
                                    const auto x = kernel::PropertyValue(home->second.first + 0.5), y = kernel::PropertyValue(home->second.second + 0.5);
                                    ev.mutations.push_back({eid, kSpawnX, kernel::MutationOp::SET, x});
                                    ev.mutations.push_back({eid, kSpawnY, kernel::MutationOp::SET, y});
                                    ev.mutations.push_back({eid, kPosX, kernel::MutationOp::SET, x});
                                    ev.mutations.push_back({eid, kPosY, kernel::MutationOp::SET, y});
                                }
                                const double happiness = std::clamp((housed ? 1.1 : 0.9) + FieldI(snap, eid, kTrustScore) * 0.004, 0.5, 1.5);
                                ev.mutations.push_back({eid, kHomeValid, kernel::MutationOp::SET, kernel::PropertyValue(housed)});
                                ev.mutations.push_back({eid, kHappiness, kernel::MutationOp::SET, kernel::PropertyValue(happiness)});
                            }
                            ev.mutations.push_back({eid, kBeliefsJson, kernel::MutationOp::SET, kernel::PropertyValue(beliefs.SerializeToJson())});
                        } else if (tag == "mob") {
                            double mx = FieldR(snap, eid, kPosX), my = FieldR(snap, eid, kPosY), mz = is_3d ? FieldR(snap, eid, kPosZ) : 0.0;
                            const std::int64_t cd = FieldI(snap, eid, kAiCooldown, 0);
                            if (cd > 0) {
                                ev.mutations.push_back({eid, kAiCooldown, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(cd - 1))});
                            }
                            if (shared->grid && shared->grid->IsSpatial()) {
                                const std::int32_t gx = static_cast<std::int32_t>(std::floor(mx));
                                const std::int32_t gy = static_cast<std::int32_t>(std::floor(my));
                                const std::int32_t gz = is_3d ? static_cast<std::int32_t>(std::floor(mz)) : 0;
                                const std::int32_t below_y = is_3d ? (gy - 1) : (gy + 1);
                                if (!shared->grid->QueryCell(gx, below_y, gz).solid) {
                                    my += is_3d ? -0.45 : 0.45;
                                    ev.mutations.push_back({eid, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(my)});
                                }
                            }
                            for (const auto& pid : living_players) {
                                const double px = FieldR(snap, pid, kPosX), py = FieldR(snap, pid, kPosY), pz = is_3d ? FieldR(snap, pid, kPosZ) : 0.0;
                                const double dx = px - mx, dy = py - my, dz = is_3d ? (pz - mz) : 0.0;
                                const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                                const float vis = (dist < 18.0) ? static_cast<float>(1.0 - dist / 18.0) : 0.0f;
                                const float fused = sensory::ComputeNoisyORMultimodalFusion(vis, 0.0f, 0.0f, 0.0f);
                                float smoothed = 0.0f;
                                core::float3 perceived{};
                                const auto st = shared->hysteresis_tracker.UpdateTarget(
                                    pid, fused, {static_cast<float>(px), static_cast<float>(py), static_cast<float>(pz)},
                                    {0.0f, 0.0f, 0.0f}, 0.05f, smoothed, perceived);
                                if (st == sensory::TrackingState::ACTIVE_TRACKING && dist > 1.2) {
                                    const double step_x = mx + (dx / (std::max)(0.01, dist)) * 0.35;
                                    const double step_z = is_3d ? (mz + (dz / (std::max)(0.01, dist)) * 0.35) : 0.0;
                                    const std::int32_t tx = static_cast<std::int32_t>(std::floor(step_x));
                                    const std::int32_t ty = static_cast<std::int32_t>(std::floor(my));
                                    const std::int32_t tz = is_3d ? static_cast<std::int32_t>(std::floor(step_z)) : 0;
                                    if (!shared->grid || !shared->grid->QueryCell(tx, ty, tz).solid) {
                                        ev.mutations.push_back({eid, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(step_x)});
                                        if (is_3d) ev.mutations.push_back({eid, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(step_z)});
                                    } else {
                                        const std::int32_t up_y = is_3d ? (ty + 1) : (ty - 1);
                                        if (!shared->grid->QueryCell(tx, up_y, tz).solid) {
                                            ev.mutations.push_back({eid, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(step_x)});
                                            ev.mutations.push_back({eid, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(my + (is_3d ? 1.0 : -1.0))});
                                            if (is_3d) ev.mutations.push_back({eid, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(step_z)});
                                        }
                                    }
                                }
                                if (dist <= 1.35 && cd <= 0 && FieldS(snap, pid, kGameMode, "survival") == "survival") {
                                    const double raw_cdmg = FieldR(snap, eid, kContactDamage, is_3d ? 3.0 : 12.0);
                                    const double def = static_cast<double>(FieldI(snap, pid, kDefense, 0));
                                    const double dmg = (std::max)(1.0, raw_cdmg - def * 0.5);
                                    const double nhp = (std::max)(0.0, FieldR(snap, pid, kHp, 20.0) - dmg);
                                    ev.mutations.push_back({pid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(nhp)});
                                    if (nhp <= 0.0) ev.mutations.push_back({pid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.mutations.push_back({eid, kAiCooldown, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{8})});
                                    EmitAudioCue(snap, shared, "hurt", px, py, pz, pid, ev);
                                }
                                break;
                            }
                        }
                    }

                    if (FieldB(snap, {10}, kMobSpawn, true) && !living_players.empty() && !cat.hostile_kinds.empty() &&
                        alive_mob_count < 8u && (snap.time % 30 == 0)) {
                        const auto anchor_p = living_players[static_cast<std::size_t>(snap.time / 30) % living_players.size()];
                        const double px = FieldR(snap, anchor_p, kPosX);
                        const double py = FieldR(snap, anchor_p, kPosY);
                        const double pz = is_3d ? FieldR(snap, anchor_p, kPosZ) : 0.0;
                        const bool underground = is_3d ? (py < static_cast<double>(cat.sea_level - 8)) : (py > static_cast<double>(cat.sea_level + 10));
                        if (is_night || underground) {
                            const bool awakened = FieldB(snap, {10}, kAwakenedMode, false);
                            const std::string mkind = cat.hostile_kinds[static_cast<std::size_t>(snap.time) % cat.hostile_kinds.size()];
                            const double sign = ((snap.time / 30) % 2 == 0) ? 1.0 : -1.0;
                            const double sx = px + sign * 10.0;
                            double sy = py;
                            if (shared->generator) {
                                sy = is_3d
                                    ? static_cast<double>(shared->generator->SurfaceHeight3D(static_cast<std::int32_t>(sx), static_cast<std::int32_t>(pz))) + 1.5
                                    : static_cast<double>(shared->generator->SurfaceY2D(static_cast<std::int32_t>(sx))) - 1.5;
                            }
                            kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                            kernel::EntityCreation mob;
                            mob.identity = alloc_id;
                            mob.fields[kClassTag] = kernel::PropertyValue(std::string("mob"));
                            mob.fields[kAlive] = kernel::PropertyValue(true);
                            mob.fields[kName] = kernel::PropertyValue(awakened ? ("觉醒" + mkind) : mkind);
                            mob.fields[kSubKind] = kernel::PropertyValue(mkind);
                            mob.fields[kFaction] = kernel::PropertyValue(std::string("hostile"));
                            mob.fields[kPosX] = kernel::PropertyValue(sx);
                            mob.fields[kPosY] = kernel::PropertyValue(sy);
                            mob.fields[kPosZ] = kernel::PropertyValue(pz);
                            mob.fields[kHalfX] = kernel::PropertyValue(0.45);
                            mob.fields[kHalfY] = kernel::PropertyValue(0.85);
                            mob.fields[kHalfZ] = kernel::PropertyValue(0.45);
                            const double mhp = (is_3d ? 20.0 : 45.0) * (awakened ? 1.8 : 1.0);
                            mob.fields[kHp] = kernel::PropertyValue(mhp);
                            mob.fields[kMaxHp] = kernel::PropertyValue(mhp);
                            mob.fields[kContactDamage] = kernel::PropertyValue((is_3d ? 3.5 : 14.0) * (awakened ? 1.5 : 1.0));
                            PushCompleteEntityCreation(*shared->catalog, ev, std::move(mob));
                        }
                    }
                    return ev;
                };
                return rt.RegisterRuleSet(kTickEcologyCognition, tick_eco);
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilityEcologyCognition), std::move(m)));
    }

    // 7. worldloom.model.combat_projectile_portal.v1 (GJK CCD projectiles, 4-class combat, bosses+MSNT, 2PC portal)
    if (wanted.contains(std::string(kBuiltinCapabilityCombatProjectilePortal))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilityCombatProjectilePortal),
            {
                {kCombatProjectile, {"worldloom.combat_portal.combat", 1, 0x4008ULL}},
                {kPortalTransfer, {"worldloom.combat_portal.portal", 1, 0x4009ULL}},
                {kTickCombatPortal, {"worldloom.combat_portal.tick", 1, 0x4017ULL}},
            },
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition combat;
                ConfigureSimulationSnapshot(combat, shared);
                combat.source = {"worldloom.combat_portal.combat", 1, 0x4008ULL};
                combat.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params) || !shared || !shared->catalog) {
                        ev.state = kernel::ActionState::REJECTED;
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const std::string op = ReadS(params, "op", "attack");
                    const std::string pname = ReadS(params, "player", "");
                    kernel::PersistentIdentity actor = pname.empty() ? snap.request.actor : FindEntityByClassAndName(snap, "player", pname);
                    if (!actor.IsValid()) actor = snap.request.actor;
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);

                    if (op == "summon_boss") {
                        const std::string bkey = ReadS(params, "boss_key", ReadS(params, "boss", ""));
                        const auto* bdef = cat.FindBoss(bkey);
                        if (!bdef) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Unknown boss key"; return ev; }
                        const kernel::PersistentIdentity bpid = alloc_id;
                        alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                        kernel::EntityCreation create;
                        create.identity = bpid;
                        create.fields[kClassTag] = kernel::PropertyValue(std::string("boss"));
                        create.fields[kAlive] = kernel::PropertyValue(true);
                        create.fields[kName] = kernel::PropertyValue(bdef->name);
                        create.fields[kSubKind] = kernel::PropertyValue(bdef->key);
                        create.fields[kFaction] = kernel::PropertyValue(std::string("boss"));
                        create.fields[kPosX] = kernel::PropertyValue(FieldR(snap, actor, kPosX, 8.0) + 6.0);
                        create.fields[kPosY] = kernel::PropertyValue(FieldR(snap, actor, kPosY, 40.0));
                        create.fields[kPosZ] = kernel::PropertyValue(FieldR(snap, actor, kPosZ, 8.0));
                        create.fields[kHalfX] = kernel::PropertyValue(bdef->half_x);
                        create.fields[kHalfY] = kernel::PropertyValue(bdef->half_y);
                        create.fields[kHalfZ] = kernel::PropertyValue(bdef->half_z);
                        create.fields[kHp] = kernel::PropertyValue(bdef->max_hp);
                        create.fields[kMaxHp] = kernel::PropertyValue(bdef->max_hp);
                        create.fields[kContactDamage] = kernel::PropertyValue(bdef->contact_damage);
                        create.fields[kBossPhase] = kernel::PropertyValue(core::i64{1});
                        PushCompleteEntityCreation(*shared->catalog, ev, std::move(create));
                        EmitAudioCue(snap, shared, "boss_summon", FieldR(snap, actor, kPosX), FieldR(snap, actor, kPosY), FieldR(snap, actor, kPosZ), bpid, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    if (op == "shoot" || op == "cast" || op == "summon") {
                        const auto item_id = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        const auto* idef = cat.FindItem(item_id);
                        const double mana_cost = idef ? static_cast<double>(idef->mana_cost) : 0.0;
                        const double cur_mana = FieldR(snap, actor, kMana, 0.0);
                        if (mana_cost > 0.0 && cur_mana < mana_cost) {
                            ev.state = kernel::ActionState::REJECTED;
                            ev.reason = "Insufficient mana";
                            return ev;
                        }
                        if (actor.value != 10) {
                            const auto bag = ListContainerItems(snap, actor, kRelContains);
                            const auto equipped = ListContainerItems(snap, actor, kRelEquipped);
                            const auto holds_weapon = [item_id](const HeldItemRef& held) { return held.item_id == item_id; };
                            const bool valid = idef && (op == "summon" ? idef->category == "summon" : op == "cast" ? idef->category == "magic" :
                                (idef->category == "ranged" || idef->ammo_item_id != 0));
                            if (!valid || (!std::any_of(bag.begin(), bag.end(), holds_weapon) &&
                                           !std::any_of(equipped.begin(), equipped.end(), holds_weapon))) {
                                ev.state = kernel::ActionState::REJECTED;
                                ev.reason = "A matching held weapon is required";
                                return ev;
                            }
                            if (idef->ammo_item_id && FieldS(snap, actor, kGameMode) != "creative") {
                                const auto ammo = std::find_if(bag.begin(), bag.end(),
                                    [&](const HeldItemRef& held) { return held.item_id == idef->ammo_item_id; });
                                if (ammo == bag.end()) {
                                    ev.state = kernel::ActionState::REJECTED;
                                    ev.reason = "No ammunition for this weapon";
                                    return ev;
                                }
                                ev.mutations.push_back({ammo->item_entity, kItemCount, kernel::MutationOp::SET,
                                    kernel::PropertyValue(core::i64{ammo->count - 1})});
                                if (ammo->count == 1) {
                                    ev.mutations.push_back({ammo->item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, ammo->rel_id, {}});
                                }
                            }
                        }
                        if (mana_cost > 0.0) {
                            ev.mutations.push_back({actor, kMana, kernel::MutationOp::SET, kernel::PropertyValue(cur_mana - mana_cost)});
                        }
                        if (op == "summon") {
                            if (!idef || idef->category != "summon") { ev.state = kernel::ActionState::REJECTED; return ev; }
                            for (const auto& [id, entity] : snap.entities) {
                                (void)entity;
                                if (FieldS(snap, id, kClassTag) == "actor" && FieldS(snap, id, kSubKind) == "summon" && FieldB(snap, id, kAlive) &&
                                    FieldI(snap, id, kOwnerEntity) == static_cast<core::i64>(actor.value))
                                    ev.mutations.push_back({id, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                            }
                            kernel::EntityCreation companion;
                            companion.identity = alloc_id;
                            companion.fields[kClassTag] = kernel::PropertyValue(std::string("actor"));
                            companion.fields[kSubKind] = kernel::PropertyValue(std::string("summon"));
                            companion.fields[kName] = kernel::PropertyValue(idef->name);
                            companion.fields[kAlive] = kernel::PropertyValue(true);
                            companion.fields[kOwnerEntity] = kernel::PropertyValue(static_cast<core::i64>(actor.value));
                            companion.fields[kContactDamage] = kernel::PropertyValue(static_cast<double>(idef->attack));
                            for (auto field : {kPosX, kPosY, kPosZ}) companion.fields[field] = kernel::PropertyValue(FieldR(snap, actor, field));
                            PushCompleteEntityCreation(*shared->catalog, ev, std::move(companion));
                            ev.state = kernel::ActionState::COMPLETED;
                            return ev;
                        }
                        const kernel::PersistentIdentity ppid = alloc_id;
                        alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                        kernel::EntityCreation proj;
                        proj.identity = ppid;
                        proj.fields[kClassTag] = kernel::PropertyValue(std::string("projectile"));
                        proj.fields[kAlive] = kernel::PropertyValue(true);
                        proj.fields[kName] = kernel::PropertyValue(idef ? idef->key : std::string("projectile"));
                        proj.fields[kOwnerEntity] = kernel::PropertyValue(static_cast<core::i64>(actor.value));
                        proj.fields[kPosX] = kernel::PropertyValue(FieldR(snap, actor, kPosX));
                        proj.fields[kPosY] = kernel::PropertyValue(FieldR(snap, actor, kPosY));
                        proj.fields[kPosZ] = kernel::PropertyValue(FieldR(snap, actor, kPosZ));
                        proj.fields[kVelX] = kernel::PropertyValue(ReadR(params, "vx", 12.0));
                        proj.fields[kVelY] = kernel::PropertyValue(ReadR(params, "vy", 0.0));
                        proj.fields[kVelZ] = kernel::PropertyValue(ReadR(params, "vz", 0.0));
                        proj.fields[kContactDamage] = kernel::PropertyValue(static_cast<double>(idef ? idef->attack : FieldI(snap, actor, kAttackPower, 5)));
                        proj.fields[kProjGravity] = kernel::PropertyValue(op == "cast" ? 0.0 : 0.25);
                        proj.fields[kProjExpireTick] = kernel::PropertyValue(static_cast<core::i64>(snap.time + 80));
                        PushCompleteEntityCreation(*shared->catalog, ev, std::move(proj));
                        EmitAudioCue(snap, shared, op, FieldR(snap, actor, kPosX), FieldR(snap, actor, kPosY), FieldR(snap, actor, kPosZ), actor, ev);
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev;
                    }

                    // Authoritative Melee Attack (NO client damage cheat; enforces AABB reach, defense, crits, knockback, PvP, loot, awakened ore seeding)
                    const bool is_3d = (cat.dimensions == 3);
                    const double ax = FieldR(snap, actor, kPosX), ay = FieldR(snap, actor, kPosY), az = is_3d ? FieldR(snap, actor, kPosZ) : 0.0;
                    const double max_reach = is_3d ? 5.0 : 6.5;
                    auto surface_dist = [&](kernel::PersistentIdentity tid) -> double {
                        const double tx = FieldR(snap, tid, kPosX), ty = FieldR(snap, tid, kPosY), tz = is_3d ? FieldR(snap, tid, kPosZ) : 0.0;
                        const double hx = FieldR(snap, tid, kHalfX, 0.45), hy = FieldR(snap, tid, kHalfY, 0.9), hz = is_3d ? FieldR(snap, tid, kHalfZ, 0.45) : 0.0;
                        const double dx = (std::max)(0.0, std::abs(tx - ax) - hx - 0.35);
                        const double dy = (std::max)(0.0, std::abs(ty - ay) - hy - 0.90);
                        const double dz = is_3d ? (std::max)(0.0, std::abs(tz - az) - hz - 0.35) : 0.0;
                        return std::sqrt(dx * dx + dy * dy + dz * dz);
                    };

                    const auto target_id = static_cast<std::uint64_t>(ReadI(params, "target_entity_id", ReadI(params, "target", 0)));
                    kernel::PersistentIdentity target{target_id};
                    if (!target.IsValid()) {
                        double best_d = max_reach;
                        for (const auto& [eid, _] : snap.entities) {
                            if (eid == actor || !FieldB(snap, eid, kAlive, true)) continue;
                            const std::string tg = FieldS(snap, eid, kClassTag);
                            if (tg != "boss" && tg != "mob" && tg != "fauna") continue;
                            const double d = surface_dist(eid);
                            if (d <= best_d) { best_d = d; target = eid; }
                        }
                    }
                    if (!target.IsValid() || !snap.HasEntity(target) || !FieldB(snap, target, kAlive, true)) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "No combat target in range";
                        return ev;
                    }
                    if (actor.value != 10 && surface_dist(target) > max_reach) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Target out of melee reach";
                        return ev;
                    }
                    const std::string target_tag = FieldS(snap, target, kClassTag);
                    if (target_tag == "player" && !FieldB(snap, {10}, kPvpEnabled, false)) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "PvP is disabled in this world";
                        return ev;
                    }
                    const double base_atk = static_cast<double>((std::max<std::int64_t>)(5, FieldI(snap, actor, kAttackPower, 5)));
                    const double raw_dmg = (actor.value == 10) ? ReadR(params, "damage", base_atk) : base_atk;
                    const bool is_crit = ((snap.time + snap.revision) % 10 == 0);
                    const double tdef = static_cast<double>(FieldI(snap, target, kDefense, 0));
                    const double dmg = (std::max)(1.0, raw_dmg * (is_crit ? 1.5 : 1.0) - tdef * 0.5);
                    const double cur_hp = FieldR(snap, target, kHp, 20.0);
                    const double next_hp = (std::max)(0.0, cur_hp - dmg);
                    ev.mutations.push_back({target, kHp, kernel::MutationOp::SET, kernel::PropertyValue(next_hp)});
                    const double kdir_x = (FieldR(snap, target, kPosX) >= ax) ? 1.0 : -1.0;
                    ev.mutations.push_back({target, kVelX, kernel::MutationOp::ADD, kernel::PropertyValue(kdir_x * 2.5)});

                    SettleCombatHit(snap, shared, actor, target, next_hp, alloc_id, ev);
                    EmitAudioCue(snap, shared, "hit", FieldR(snap, target, kPosX), FieldR(snap, target, kPosY), FieldR(snap, target, kPosZ), target, ev);
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kCombatProjectile, combat); rc != core::ErrorCode::SUCCESS) return rc;

                // Cross-world portal semantic item debit/credit (2PC ledger idempotency)
                kernel::RuleDefinition portal;
                ConfigureSimulationSnapshot(portal, shared);
                portal.source = {"worldloom.combat_portal.portal", 1, 0x4009ULL};
                portal.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    core::Value params;
                    if (!DecodePayload(snap.request.parameters, params) || !shared || !shared->catalog) {
                        ev.state = kernel::ActionState::REJECTED;
                        return ev;
                    }
                    const auto& cat = *shared->catalog;
                    const std::string op = ReadS(params, "op", "debit");
                    if (op != "debit" && op != "credit") {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Cross-world transfers require the host coordinator";
                        return ev;
                    }
                    const std::string transfer_id = ReadS(params, "transfer_id", "");
                    const std::string pname = ReadS(params, "player", "");
                    const std::string meaning = ReadS(params, "meaning", "");
                    const std::int64_t count = (std::max<std::int64_t>)(1, ReadI(params, "count", 1));
                    const kernel::PersistentIdentity wpid{10};
                    std::string ledger = FieldS(snap, wpid, kPortalLedgerCsv);
                    if (transfer_id.find(',') != std::string::npos) {
                        ev.state = kernel::ActionState::REJECTED;
                        ev.reason = "Invalid portal transfer identifier";
                        return ev;
                    }
                    if (!transfer_id.empty() && ("," + ledger + ",").find("," + transfer_id + ",") != std::string::npos) {
                        ev.state = kernel::ActionState::COMPLETED;
                        return ev; // Idempotent replay
                    }
                    kernel::PersistentIdentity actor = FindEntityByClassAndName(snap, "player", pname);
                    if (!actor.IsValid()) actor = snap.request.actor;
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                    const auto* idef = cat.FindItemByMeaning(meaning);
                    if (!idef) {
                        const auto iid = static_cast<std::uint16_t>(ReadI(params, "item_id", 0));
                        idef = cat.FindItem(iid);
                    }
                    if (!idef) { ev.state = kernel::ActionState::REJECTED; ev.reason = "No matching item for semantic meaning"; return ev; }

                    if (op == "debit") {
                        bool ok = false;
                        for (const auto& bi : ListContainerItems(snap, actor, kRelContains)) {
                            if (bi.item_id == idef->id && bi.count >= count) {
                                if (bi.count == count) {
                                    ev.mutations.push_back({bi.item_entity, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                    ev.relation_effects.push_back({kernel::RelationEffectKind::CLOSE, bi.rel_id, {}});
                                } else {
                                    ev.mutations.push_back({bi.item_entity, kItemCount, kernel::MutationOp::SET,
                                        kernel::PropertyValue(static_cast<core::i64>(bi.count - count))});
                                }
                                ok = true;
                                break;
                            }
                        }
                        if (!ok) { ev.state = kernel::ActionState::REJECTED; ev.reason = "Insufficient item for portal transfer"; return ev; }
                    } else if (op == "credit") {
                        AppendItemToContainer(snap, cat, actor, idef->id, count, idef->max_durability, ReadS(params, "prefix", ""), alloc_id, ev);
                    }
                    if (!transfer_id.empty()) {
                        if (!ledger.empty()) ledger += ",";
                        ledger += transfer_id;
                        ev.mutations.push_back({wpid, kPortalLedgerCsv, kernel::MutationOp::SET, kernel::PropertyValue(ledger)});
                    }
                    EmitAudioCue(snap, shared, "portal", FieldR(snap, actor, kPosX), FieldR(snap, actor, kPosY), FieldR(snap, actor, kPosZ), actor, ev);
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                if (const auto rc = rt.RegisterRuleSet(kPortalTransfer, portal); rc != core::ErrorCode::SUCCESS) return rc;

                // Combat tick: step projectiles via WorldCapabilityRouter -> BuiltinGjkCcdDriver + gravity + expire
                kernel::RuleDefinition tick_combat;
                ConfigureSimulationSnapshot(tick_combat, shared);
                tick_combat.source = {"worldloom.combat_portal.tick", 1, 0x4017ULL};
                tick_combat.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    if (!shared) return ev;
                    driver::WorldDriverContext dctx{};
                    dctx.snapshot = &snap;
                    dctx.execution_tick = static_cast<core::u64>(snap.time);
                    dctx.delta_time = 0.05;
                    // Resolve the current world policy at contact time, including
                    // changes made while an entity was already in flight.
                    static constexpr std::string_view player_class = "player";
                    if (!FieldB(snap, {10}, kPvpEnabled, false))
                        dctx.SetExtension("physics.ccd.non_colliding_class", &player_class);
                    driver::WorldPatchBatch batch;
                    static_cast<void>(shared->capability_router.DispatchCapability(driver::CapabilityKeys::kPhysicsCcd, dctx, batch, true));
                    kernel::PersistentIdentity alloc_id = NextFreeEntityId(snap);
                    std::set<kernel::PersistentIdentity> defeated;
                    std::map<kernel::PersistentIdentity, double> health;
                    std::map<kernel::PersistentIdentity, kernel::PersistentIdentity> attackers;
                    for (const auto& patch : batch.Patches()) {
                        if (patch.field_id == kHp && patch.op == driver::WorldPatchOp::SET &&
                            patch.value.Kind() == kernel::PropertyValueKind::REAL) {
                            health[patch.entity] = std::get<double>(patch.value.StorageValue());
                            attackers[patch.entity] = patch.source_entity;
                        }
                    }
                    for (const auto& [target, hp] : health) {
                        if (hp <= 0.0) defeated.insert(target);
                        const auto attacker = attackers.at(target);
                        SettleCombatHit(snap, shared, attacker.IsValid() ? attacker : kernel::PersistentIdentity{10}, target, hp, alloc_id, ev);
                        ev.mutations.push_back({target, kHp, kernel::MutationOp::SET, kernel::PropertyValue(hp)});
                    }
                    static_cast<void>(driver::WorldPatchCompactor::Compact(batch));
                    for (const auto& p : batch.Patches()) {
                        if (p.field_id == kHp) continue;
                        if (auto m = p.ToStateMutation()) ev.mutations.push_back(*m);
                    }
                    const bool is_3d = (shared->catalog && shared->catalog->dimensions == 3);
                    for (const auto& [id, entity] : snap.entities) {
                        (void)entity;
                        if (FieldS(snap, id, kClassTag) != "actor" || FieldS(snap, id, kSubKind) != "summon" || !FieldB(snap, id, kAlive)) continue;
                        const kernel::PersistentIdentity owner{static_cast<core::u64>(FieldI(snap, id, kOwnerEntity))};
                        if (!snap.HasEntity(owner) || !FieldB(snap, owner, kAlive)) {
                            ev.mutations.push_back({id, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                            continue;
                        }
                        auto target = owner;
                        double nearest = 12.0;
                        const double x = FieldR(snap, id, kPosX), y = FieldR(snap, id, kPosY);
                        for (const auto& [enemy, state] : snap.entities) {
                            (void)state;
                            const auto tag = FieldS(snap, enemy, kClassTag);
                            if ((tag != "boss" && tag != "mob") || !FieldB(snap, enemy, kAlive) || defeated.contains(enemy)) continue;
                            const double distance = std::hypot(FieldR(snap, enemy, kPosX) - x, FieldR(snap, enemy, kPosY) - y);
                            if (distance < nearest) { nearest = distance; target = enemy; }
                        }
                        const double dx = FieldR(snap, target, kPosX) - x, dy = FieldR(snap, target, kPosY) - y;
                        const double scale = 1.0 / (std::max)(1.0, std::hypot(dx, dy));
                        ev.mutations.push_back({id, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(x + dx * scale)});
                        ev.mutations.push_back({id, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(y + dy * scale)});
                        auto cd = FieldI(snap, id, kAiCooldown);
                        if (cd > 0) --cd;
                        else if (target != owner && nearest <= 2.0) {
                            auto [where, inserted] = health.try_emplace(target, FieldR(snap, target, kHp));
                            (void)inserted;
                            double& hp = where->second;
                            hp = (std::max)(0.0, hp - FieldR(snap, id, kContactDamage));
                            ev.mutations.push_back({target, kHp, kernel::MutationOp::SET, kernel::PropertyValue(hp)});
                            SettleCombatHit(snap, shared, owner, target, hp, alloc_id, ev);
                            if (hp == 0.0) defeated.insert(target);
                            cd = 5;
                        }
                        ev.mutations.push_back({id, kAiCooldown, kernel::MutationOp::SET, kernel::PropertyValue(cd)});
                    }
                    for (const auto& [bid, _] : snap.entities) {
                        if (defeated.contains(bid) || FieldS(snap, bid, kClassTag) != "boss" || !FieldB(snap, bid, kAlive, true)) continue;
                        const double bx = FieldR(snap, bid, kPosX), by = FieldR(snap, bid, kPosY), bz = is_3d ? FieldR(snap, bid, kPosZ) : 0.0;
                        const std::int64_t cd = FieldI(snap, bid, kAiCooldown, 0);
                        if (cd > 0) ev.mutations.push_back({bid, kAiCooldown, kernel::MutationOp::SET, kernel::PropertyValue(static_cast<core::i64>(cd - 1))});
                        const std::int64_t phase = FieldI(snap, bid, kBossPhase, 1);
                        for (const auto& [pid, __] : snap.entities) {
                            if (FieldS(snap, pid, kClassTag) != "player" || !FieldB(snap, pid, kAlive, true)) continue;
                            const double px = FieldR(snap, pid, kPosX), py = FieldR(snap, pid, kPosY), pz = is_3d ? FieldR(snap, pid, kPosZ) : 0.0;
                            const double dx = px - bx, dy = py - by, dz = is_3d ? (pz - bz) : 0.0;
                            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                            if (dist > 1.8 && dist < 32.0) {
                                const double spd = (phase >= 2) ? 0.55 : 0.35;
                                ev.mutations.push_back({bid, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(bx + (dx / dist) * spd)});
                                ev.mutations.push_back({bid, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(by + (dy / dist) * (spd * 0.5))});
                                if (is_3d) ev.mutations.push_back({bid, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(bz + (dz / dist) * spd)});
                            }
                            if (dist <= 2.2 && cd <= 0 && FieldS(snap, pid, kGameMode, "survival") == "survival") {
                                const double cdmg = FieldR(snap, bid, kContactDamage, 20.0);
                                const double def = static_cast<double>(FieldI(snap, pid, kDefense, 0));
                                const double dmg = (std::max)(1.0, cdmg - def * 0.5);
                                const double nhp = (std::max)(0.0, FieldR(snap, pid, kHp, 20.0) - dmg);
                                ev.mutations.push_back({pid, kHp, kernel::MutationOp::SET, kernel::PropertyValue(nhp)});
                                if (nhp <= 0.0) ev.mutations.push_back({pid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                                ev.mutations.push_back({bid, kAiCooldown, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{10})});
                                EmitAudioCue(snap, shared, "hurt", px, py, pz, pid, ev);
                            } else if (phase >= 2 && cd <= 0 && dist > 3.0 && dist < 24.0) {
                                const kernel::PersistentIdentity ppid = alloc_id;
                                alloc_id = kernel::PersistentIdentity{alloc_id.value + 1};
                                kernel::EntityCreation proj;
                                proj.identity = ppid;
                                proj.fields[kClassTag] = kernel::PropertyValue(std::string("projectile"));
                                proj.fields[kAlive] = kernel::PropertyValue(true);
                                proj.fields[kName] = kernel::PropertyValue(std::string("boss_bolt"));
                                proj.fields[kOwnerEntity] = kernel::PropertyValue(static_cast<core::i64>(bid.value));
                                proj.fields[kPosX] = kernel::PropertyValue(bx);
                                proj.fields[kPosY] = kernel::PropertyValue(by);
                                proj.fields[kPosZ] = kernel::PropertyValue(bz);
                                proj.fields[kVelX] = kernel::PropertyValue((dx / dist) * 10.0);
                                proj.fields[kVelY] = kernel::PropertyValue((dy / dist) * 10.0);
                                proj.fields[kVelZ] = kernel::PropertyValue(is_3d ? (dz / dist) * 10.0 : 0.0);
                                proj.fields[kContactDamage] = kernel::PropertyValue(FieldR(snap, bid, kContactDamage, 18.0) * 0.7);
                                proj.fields[kProjGravity] = kernel::PropertyValue(0.0);
                                proj.fields[kProjExpireTick] = kernel::PropertyValue(static_cast<core::i64>(snap.time + 50));
                                PushCompleteEntityCreation(*shared->catalog, ev, std::move(proj));
                                ev.mutations.push_back({bid, kAiCooldown, kernel::MutationOp::SET, kernel::PropertyValue(core::i64{15})});
                            }
                            break;
                        }
                    }
                    for (const auto& [eid, _] : snap.entities) {
                        if (FieldS(snap, eid, kClassTag) != "projectile" || !FieldB(snap, eid, kAlive, true)) continue;
                        if (snap.time >= FieldI(snap, eid, kProjExpireTick, 0)) {
                            ev.mutations.push_back({eid, kAlive, kernel::MutationOp::SET, kernel::PropertyValue(false)});
                            continue;
                        }
                        const double dt = 0.05;
                        const double gsign = (shared->catalog && shared->catalog->dimensions == 2) ? 1.0 : -1.0;
                        const double px = FieldR(snap, eid, kPosX) + FieldR(snap, eid, kVelX) * dt;
                        const double vy = FieldR(snap, eid, kVelY) + gsign * FieldR(snap, eid, kProjGravity, 0.25) * 9.81 * dt;
                        const double py = FieldR(snap, eid, kPosY) + vy * dt;
                        const double pz = FieldR(snap, eid, kPosZ) + FieldR(snap, eid, kVelZ) * dt;
                        ev.mutations.push_back({eid, kPosX, kernel::MutationOp::SET, kernel::PropertyValue(px)});
                        ev.mutations.push_back({eid, kPosY, kernel::MutationOp::SET, kernel::PropertyValue(py)});
                        ev.mutations.push_back({eid, kPosZ, kernel::MutationOp::SET, kernel::PropertyValue(pz)});
                        ev.mutations.push_back({eid, kVelY, kernel::MutationOp::SET, kernel::PropertyValue(vy)});
                    }
                    return ev;
                };
                return rt.RegisterRuleSet(kTickCombatPortal, tick_combat);
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilityCombatProjectilePortal), std::move(m)));
    }

    // 8. worldloom.model.spatial_projection.v1
    if (wanted.contains(std::string(kBuiltinCapabilitySpatialProjection))) {
        auto m = MakeModelSkeleton(
            std::string(kBuiltinCapabilitySpatialProjection),
            {{4018ULL, {"worldloom.spatial_projection.sync", 1, 0x4018ULL}}},
            [shared](kernel::WorldRuntime& rt, std::string*) -> core::ErrorCode {
                kernel::RuleDefinition sync_rule;
                sync_rule.source = {"worldloom.spatial_projection.sync", 1, 0x4018ULL};
                sync_rule.evaluator = [shared](const kernel::ActionSnapshot& snap) -> kernel::ActionEvaluation {
                    if (shared && shared->grid) shared->grid->SyncFromSnapshot(snap);
                    SyncMsntTreePostCommit(shared, snap);
                    kernel::ActionEvaluation ev;
                    ev.state = kernel::ActionState::COMPLETED;
                    return ev;
                };
                return rt.RegisterRuleSet(4018ULL, sync_rule);
            },
            [shared](const kernel::WorldSnapshot& snap, kernel::PersistentIdentity, std::string_view,
                     WorldModelQueryResult* out, std::string*) {
                out->knowledge = WorldModelKnowledge::KNOWN;
                std::string json = "{}";
                if (shared && shared->grid) {
                    const auto mv = shared->grid->BuildManifestJson("world", snap);
                    (void)core::SerializeCanonicalJson(mv, json, nullptr, ModelJsonLimits());
                }
                out->value = kernel::PropertyValue(std::move(json));
                out->source = std::string(kBuiltinCapabilitySpatialProjection);
                return core::ErrorCode::SUCCESS;
            });
        providers.push_back(WrapProvider(std::string(kBuiltinCapabilitySpatialProjection), std::move(m)));
    }

    return providers;
}

} // namespace worldloom::package::construction
