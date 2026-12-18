#include "play/imports.hpp"
#include "motion.hpp"

namespace worldloom::apps::construction {
using namespace core;
using namespace kernel;
using namespace package;

std::unique_ptr<ParticipantActions> NewAgent();
AgentContract Protocol();
namespace {
StreamPolicy Policy() {
    external::WorldAoiSchemaConfig cfg{};
    cfg.field_entity_kind = package::construction::GenericWorldFields::kClassTag;
    cfg.field_alive       = package::construction::GenericWorldFields::kAlive;
    cfg.field_pos_x       = package::construction::GenericWorldFields::kPosX;
    cfg.field_pos_y       = package::construction::GenericWorldFields::kPosY;
    cfg.field_pos_z       = package::construction::GenericWorldFields::kPosZ;
    cfg.kind_partition_override=2u;
    cfg.partition_class="chunk";
    cfg.authority_class="world_authority";
    cfg.anchor_class="block_entity";
    cfg.rel_type_contains = package::construction::GenericWorldRelations::kRelContains.type_id;
    cfg.rel_type_equipped = package::construction::GenericWorldRelations::kRelEquipped.type_id;
    cfg.attr_slot_index   = 1u;
    cfg.field_cell_x      = package::construction::GenericWorldFields::kCellX;
    cfg.field_cell_y      = package::construction::GenericWorldFields::kCellY;
    cfg.field_cell_z      = package::construction::GenericWorldFields::kCellZ;
    StreamPolicy policy{};
    policy.schema=cfg;
    using namespace package::construction::GenericWorldFields;
    policy.hidden_fields={kPortalLedgerCsv,kChunkBlobB64,kResidentState,kResidentPolicy};
    for (auto id=kDriveHunger;id<=kControlMode;++id) policy.personal_fields.insert(id);
    policy.ownership={package::construction::GenericWorldRelations::kRelContains,package::construction::GenericWorldRelations::kRelEquipped};
    policy.owner_role=package::construction::GenericWorldRelations::kRoleSrc;
    policy.dependent_role=package::construction::GenericWorldRelations::kRoleDst;
    policy.radius=6;
    policy.offset=0.5;
    policy.visibility=[](const kernel::EntityState& ent) {
        using Visibility=StreamPolicy::Visibility;
        const auto tag=[&](core::u32 field) -> std::string_view {
            const auto it=ent.fields.find(field);
            if (it!=ent.fields.end()) if (const auto* name=std::get_if<std::string>(&it->second.StorageValue())) return *name;
            return {};
        };
        const auto cls=tag(kClassTag);
        if (cls=="chunk") return Visibility::Hidden;
        if (cls=="item_stack") return Visibility::Owned;
        if (cls=="block_entity" && (tag(kSubKind)=="chest" || tag(kSubKind)=="furnace")) return Visibility::Proximity;
        return Visibility::Public;
    };
    return policy;
}

[[nodiscard]] SoundProfile ClassifyAudioCue(std::string_view cue) noexcept {
    if (cue.find("step") != std::string_view::npos || cue.find("walk") != std::string_view::npos) {
        return {sensory::SoundCategory::SOUND_FOOTSTEP, {48.0f, 1u}};
    }
    if (cue.find("explode") != std::string_view::npos || cue.find("tnt") != std::string_view::npos) {
        return {sensory::SoundCategory::SOUND_EXPLOSION, {120.0f, 3u}};
    }
    if (cue.find("chat") != std::string_view::npos || cue.find("npc") != std::string_view::npos) {
        return {sensory::SoundCategory::SOUND_DIALOGUE, {58.0f, 4u}};
    }
    if (cue.find("hit") != std::string_view::npos || cue.find("hurt") != std::string_view::npos ||
        cue.find("attack") != std::string_view::npos || cue.find("boss") != std::string_view::npos ||
        cue.find("mine") != std::string_view::npos || cue.find("shoot") != std::string_view::npos) {
        return {sensory::SoundCategory::SOUND_COMBAT, {82.0f, 2u}};
    }
    return {sensory::SoundCategory::SOUND_WILDFIRE, {66.0f, 5u}};
}



bool Decode(const RuntimeWorld& world,const InputFrame& cmd,std::string_view participant,ActionRequest& req) {
    const auto* state=package::construction::Context(View(world).generic_shared);
    if (!state) return false;
    Value::Object payload;
    common_detail::PutField(payload, "player", Value{std::string(participant)});

    if (cmd.type == external::WorldStreamFrameType::CLIENT_SPATIAL_ACTION) {
        const auto& sa = cmd.spatial;
        common_detail::PutField(payload, "x", Runtime().MakeDecimalI64(sa.cell_x));
        common_detail::PutField(payload, "y", Runtime().MakeDecimalI64(sa.cell_y));
        common_detail::PutField(payload, "z", Runtime().MakeDecimalI64(sa.cell_z));
        if (sa.action_kind == 1u) {
            req.rule_id = package::construction::GenericWorldRuleIds::kSpatialEdit;
            common_detail::PutField(payload, "op", Value{sa.layer == 1u ? "mine_wall" : "mine"});
        } else if (sa.action_kind == 2u) {
            req.rule_id = package::construction::GenericWorldRuleIds::kSpatialEdit;
            if (sa.layer == 1u) {
                common_detail::PutField(payload, "op", Value{"place_wall"});
                common_detail::PutField(payload, "wall_id", Runtime().MakeDecimalU64(sa.material_or_item_id));
            } else {
                common_detail::PutField(payload, "op", Value{"place"});
                common_detail::PutField(payload, "item_id", Runtime().MakeDecimalU64(sa.material_or_item_id));
            }
        } else if (sa.action_kind == 3u) {
            req.rule_id = package::construction::GenericWorldRuleIds::kSignalInteract;
            common_detail::PutField(payload, "channel", Runtime().MakeDecimalU64(sa.layer));
        } else if (sa.action_kind == 4u || sa.action_kind == 5u) {
            req.rule_id = package::construction::GenericWorldRuleIds::kSpatialEdit;
            common_detail::PutField(payload, "op", Value{sa.action_kind == 4u ? "place_signal" : "remove_signal"});
            common_detail::PutField(payload, "channel", Runtime().MakeDecimalU64(sa.layer));
        } else if (sa.action_kind == 6u) {
            req.rule_id = package::construction::GenericWorldRuleIds::kCombatProjectile;
            common_detail::PutField(payload, "op", Value{"attack"});
            common_detail::PutField(payload, "item_id", Runtime().MakeDecimalU64(sa.material_or_item_id));
        } else {
            return false;
        }
    } else if (cmd.type == external::WorldStreamFrameType::CLIENT_CONTAINER_ACTION) {
        const auto& ca = cmd.container;
        req.rule_id = package::construction::GenericWorldRuleIds::kContainerCraft;
        common_detail::PutField(payload, "item_id", Runtime().MakeDecimalU64(ca.count_or_recipe_id));
        common_detail::PutField(payload, "slot", Runtime().MakeDecimalI64(ca.dst_slot));
        if (ca.action_kind == 1u) {
            common_detail::PutField(payload, "op", Value{ca.src_slot >= 0 ? "chest_store" : "chest_take"});
            common_detail::PutField(payload, "container_id", Runtime().MakeDecimalU64(ca.container_entity_id));
        } else if (ca.action_kind == 2u) {
            common_detail::PutField(payload, "op", Value{"equip"});
        } else if (ca.action_kind == 3u) {
            common_detail::PutField(payload, "op", Value{"unequip"});
        } else if (ca.action_kind == 4u) {
            common_detail::PutField(payload, "op", Value{"drop"});
        } else if (ca.action_kind == 5u) {
            common_detail::PutField(payload, "op", Value{"craft"});
            if (state && state->catalog &&
                ca.count_or_recipe_id < state->catalog->recipes.size()) {
                common_detail::PutField(payload, "recipe_id",
                    Value{state->catalog->recipes[ca.count_or_recipe_id].id});
            }
        } else if (ca.action_kind == 6u) {
            req.rule_id = package::construction::GenericWorldRuleIds::kJoinOrMove;
            common_detail::PutField(payload, "op", Value{"consume"});
        } else {
            return false;
        }
    }

    req.parameters = Runtime().EncodePackageOpParams(Runtime().SerializeCompactJson(common_detail::MakeObject(std::move(payload))));
    return View(world).Interactive(req.rule_id);
}
std::unique_ptr<MotionDriver> NewMotion() {return std::make_unique<KinematicSimulationLayer>();}
} // namespace
} // namespace worldloom::apps::construction

namespace worldloom::apps {
const PlayExtension& ConstructionPlayExtension() {
    static const PlayExtension api{package::construction::extension_id,construction::NewMotion,construction::NewAgent,
        construction::Policy(),construction::Decode,construction::ClassifyAudioCue,
        {{"construction.2d","side.js"},{"construction.3d","volume.js"}},construction::Protocol};
    return api;
}
} // namespace worldloom::apps
