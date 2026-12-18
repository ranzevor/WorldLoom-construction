#include "construction.hpp"
#include "catalog_numbers.hpp"

namespace worldloom::package::construction {
namespace {
using namespace core;
std::string Text(const Value& object,std::string_view key) {
    const auto* raw=Member(object,key);
    const auto* text=raw?std::get_if<std::string>(&raw->data):nullptr;
    return text?*text:std::string{};
}
const Value& Section(const Value& object,std::string_view key) {
    static const Value empty;
    const auto* raw=Member(object,key);
    return raw?*raw:empty;
}
std::int32_t Size(const Value& obj,std::string_view key) {
    const auto n=numbers::ReadI64(obj,key);
    if (n<=0 || n>1'048'576) return 0;
    return static_cast<std::int32_t>(n);
}

bool Load(LoadedWorldPackage& package,std::string& error) {
    auto content=std::make_shared<Content>();
    auto& catalog=content->catalog;
    if (!GenericContentCatalog::FromValue(package.content_catalog_json,catalog)) {
        error=package.package_id+": invalid construction content catalog";
        return false;
    }
    if ((catalog.dimensions!=2 && catalog.dimensions!=3) ||
        catalog.dimensions!=Size(package.renderer_binding_json,"dimensions")) {
        error=package.package_id+": the content and renderer must declare the same supported dimensions";
        return false;
    }
    if (catalog.renderer_kind!=Text(package.renderer_binding_json,"renderer_kind")) {
        error=package.package_id+": renderer kind does not match the content catalog";
        return false;
    }
    if (core::Member(package.definition_catalog_json,"state")) {
        error=package.package_id+": conflicting object state and construction opening";
        return false;
    }
    if (catalog.display_name.empty()) catalog.display_name=package.display_name;
    if (catalog.catalog_id.empty()) catalog.catalog_id=package.package_id+".catalog";
    const auto& settings=Section(package.definition_catalog_json,"settings");
    if (!Member(settings,"initial") || !Member(settings,"classes") ||
        Text(package.renderer_binding_json,"presenter").empty()) {
        error="Construction packages must specify their opening state, classes and presenter";
        return false;
    }
    package.dimensions=catalog.dimensions;
    package.is_spatial=true;
    package.content=std::move(content);
    return true;
}
} // namespace

bool Content::Instantiate(const LoadedWorldPackage& package,const core::Value& params,
                          PackageAssembly& assembly,std::string& error) const {
    using namespace core;
    const auto& settings=Section(package.definition_catalog_json,"settings");
    const auto option=[&](std::string_view name) {
        return Member(params,name)?Text(params,name):Text(Section(package.instantiation_params_schema,name),"default");
    };
    const auto& size=Section(Section(settings,"sizes"),option("size"));
    const auto width=Size(Member(params,"width")?params:size,"width");
    const auto height=Size(Member(params,"height")?params:size,"height");
    const auto seed=option("seed");
    if (seed.empty()) {error="A generation seed is required";return false;}
    auto shared=CreateGenericWorldSharedState(catalog,seed,width,height,package.driver_capabilities);
    if (!shared || !shared->grid || !shared->generator) {error="Cannot create construction space";return false;}
    shared->extension=std::string(extension_id);
    shared->creative_on_first_join=option("mode")=="creative";
    shared->position_fields={GenericWorldFields::kPosX,GenericWorldFields::kPosY,GenericWorldFields::kPosZ};
    shared->snapshot_filter=InactiveProjectileFilter();
    shared->instance_parameters=params;
    if (!Member(params,"seed"))
        std::get<Value::Object>(shared->instance_parameters.data).emplace_back("seed",Value(seed));
    assembly.context=shared;
    assembly.bindings=BuildGenericWorldFieldBindings();
    assembly.relations=BuildGenericWorldRelationOptions();
    assembly.components=catalog.entity_components;
    assembly.providers=CreateProviders(shared,package.capability_bindings);
    using namespace GenericWorldRuleIds;
    std::set<kernel::RuleId> rules;
    for (const auto& provider:assembly.providers)
        for (const auto& [rule,_]:provider->descriptor.contract.rule_sources) rules.insert(rule);
    for (const auto& action:Commands()) {
        if (!rules.contains(action.rule)) continue;
        shared->actions.emplace(action.name,action.rule);
        assembly.payload_rules.insert(action.rule);
    }
    shared->participant_class="player";
    shared->participant_property="player";
    shared->join_operation="join";
    if (rules.contains(kJoinOrMove)) {
        shared->join_rule=kJoinOrMove;
        shared->action_variants.emplace(std::make_pair("social","chat"),kJoinOrMove);
    }
    shared->wrapped_parameters=assembly.payload_rules;
    shared->privileged_commands.insert("set_gamemode");
    if (rules.contains(kEnvPolicyPatch)) shared->author_operations.insert(kEnvPolicyPatch);
    if (rules.contains(kPortalTransfer)) shared->coordinated_operations.emplace(kPortalTransfer,"portal_transfer");
    const auto* tags=std::get_if<Value::Array>(&Section(settings,"classes").data);
    if (!tags) {error="Invalid construction classes";return false;}
    for (const auto& entry:*tags) {
        const auto* name=std::get_if<std::string>(&entry.data);
        if (!name || name->empty()) {error="Invalid construction class";return false;}
        assembly.spawnable.push_back(*name);
    }
    const auto& initial=Section(settings,"initial");
    const auto dec=[](const std::string& text) {
        std::string result;
        (void)NormalizeNumber(text,result);
        return Value(Decimal{std::move(result)});
    };
    NativeEntityDefinition world_ent;
    world_ent.id = assembly.authority;
    world_ent.overrides = {
        {{"meta", "class_tag"}, core::Value("world_authority")},
        {{"meta", "alive"}, core::Value(true)},
        {{"meta", "name"}, core::Value(shared->catalog->display_name)},
        {{"world", "seed_text"}, core::Value(shared->generator->SeedText())},
        {{"world", "seed_u64"}, dec(std::to_string(static_cast<std::int64_t>(shared->generator->Seed() & 0x7FFFFFFFFFFFFFFFULL)))},
        {{"world", "dimensions"}, dec(std::to_string(shared->catalog->dimensions))},
        {{"world", "world_width"}, dec(std::to_string(shared->generator->Width()))},
        {{"world", "world_height"}, dec(std::to_string(shared->generator->Height()))},
        {{"world", "day_time"}, Section(initial,"day_time")},
        {{"world", "weather"}, Section(initial,"weather")},
        {{"world", "gravity_scale"}, Section(initial,"gravity_scale")},
        {{"world", "day_speed"}, Section(initial,"day_speed")},
        {{"world", "fire_spread"}, Section(initial,"fire_spread")},
        {{"world", "mob_spawn"}, Section(initial,"mob_spawn")},
        {{"world", "content_catalog_ref"}, core::Value(shared->catalog->catalog_id)},
    };
    assembly.entities.push_back(std::move(world_ent));

    std::uint64_t next_eid = 100;
    for (const auto& npc : shared->catalog->npc_archetypes) {
        NativeEntityDefinition ne;
        ne.id = next_eid++;
        const double sx = shared->catalog->dimensions == 3
            ? 10.5 + static_cast<double>(next_eid - 100) * 2.0
            : static_cast<double>(shared->generator->Width() / 2 + 9);
        const double sy = shared->catalog->dimensions == 3
            ? static_cast<double>(shared->generator->SurfaceHeight3D(static_cast<std::int32_t>(sx), 10)) + 1.0
            : static_cast<double>(shared->generator->SurfaceY2D(static_cast<std::int32_t>(sx))) - 2.0;
        ne.overrides = {
            {{"meta", "class_tag"}, core::Value("npc")},
            {{"meta", "alive"}, core::Value(true)},
            {{"meta", "name"}, core::Value(npc.name)},
            {{"meta", "sub_kind"}, core::Value(npc.role)},
            {{"spatial", "pos_x"}, dec(std::to_string(static_cast<std::int64_t>(sx)))},
            {{"spatial", "pos_y"}, dec(std::to_string(static_cast<std::int64_t>(sy)))},
            {{"spatial", "pos_z"}, dec(shared->catalog->dimensions == 3 ? "10" : "0")},
            {{"vitality", "hp"}, Section(initial,"resident_health")},
            {{"vitality", "max_hp"}, Section(initial,"resident_health")},
            {{"combat", "faction"}, core::Value("friendly")},
            {{"cognition", "happiness"}, dec("1")},
        };
        assembly.entities.push_back(std::move(ne));
    }
    for (const auto& fk : shared->catalog->fauna_kinds) {
        NativeEntityDefinition fe;
        fe.id = next_eid++;
        fe.overrides = {
            {{"meta", "class_tag"}, core::Value("fauna")},
            {{"meta", "alive"}, core::Value(true)},
            {{"meta", "name"}, core::Value(fk)},
            {{"meta", "sub_kind"}, core::Value(fk)},
            {{"spatial", "pos_x"}, dec(std::to_string(static_cast<std::int64_t>(14 + (next_eid % 10))))},
            {{"spatial", "pos_y"}, dec("42")},
            {{"spatial", "pos_z"}, dec(shared->catalog->dimensions == 3 ? "14" : "0")},
            {{"vitality", "hp"}, Section(initial,"fauna_health")},
            {{"vitality", "max_hp"}, Section(initial,"fauna_health")},
            {{"combat", "faction"}, core::Value("wildlife")},
        };
        assembly.entities.push_back(std::move(fe));
    }
    return true;
}

} // namespace worldloom::package::construction

namespace worldloom::package {
const PackageExtension& ConstructionPackageExtension() {
    static const PackageExtension provider{construction::extension_id,construction::Load};
    return provider;
}
}
