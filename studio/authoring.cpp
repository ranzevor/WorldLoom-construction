#include "studio/imports.hpp"
#include "authoring_building.hpp"
#include <worldloom/sdk/v1/schema.hpp>
#include "authoring_spatial.hpp"
#include <worldloom/package/object_state.hpp>

#include <worldloom/narrative/class_operation.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <set>

#include <worldloom/sdk/v1/studio.hpp>
#include <worldloom/sdk/v1/play.hpp>
#include "models/construction.hpp"
#include <worldloom/sdk/v1/opening.hpp>

namespace worldloom::apps::construction {
namespace {

using namespace core;
using namespace kernel;
using namespace package;
using namespace package::construction;
bool CanEditCells(const LoadedWorldPackage&);
using namespace authoring_schema;
using common_detail::ReadString;
using sub_detail::DecU64;
using sub_detail::ReadU64Json;

bool Contains(const std::vector<std::string>& entries,std::string_view key) {
    return std::find(entries.begin(),entries.end(),key)!=entries.end();
}

struct PolicyField {
    const char* name;
    u32 id;
    const char* title;
    std::string_view binding;
    std::string_view driver_key;
    Value schema, initial;

    bool Enabled(const LoadedWorldPackage& pkg) const {
        // The patch rule and the consumer of a setting can be different providers.
        if (!Contains(pkg.capability_bindings,kBuiltinCapabilityCellularCircuit) ||
            !Contains(pkg.capability_bindings,binding)) return false;
        if (id==GenericWorldFields::kResidentPolicy &&
            (!package::construction::Catalog(pkg) || package::construction::Catalog(pkg)->npc_archetypes.empty())) return false;
        if (id==GenericWorldFields::kMobSpawn &&
            (!package::construction::Catalog(pkg) || package::construction::Catalog(pkg)->hostile_kinds.empty())) return false;
        const auto& enabled=pkg.driver_capabilities;
        if (driver_key.empty() || Contains(enabled,driver_key)) return true;
        if (driver_key==driver::CapabilityKeys::kAtmosphereWeather)
            return Contains(enabled,"worldloom.atmosphere.weather.v1") || Contains(enabled,"atmosphere.weather");
        if (driver_key==driver::CapabilityKeys::kCellularFire)
            return Contains(enabled,"worldloom.fire.cellular.v1") || Contains(enabled,"fire.cellular");
        return false;
    }
};

const Value::Object weather_names{{"clear",Value("晴朗")},{"rain",Value("下雨")},{"storm",Value("雷暴")}};

Value ResidentSchema() {
    const auto object=[](Value::Object fields,Value::Array required) {
        return Value(Value::Object{{"type",Value("object")},{"properties",Value(std::move(fields))},
            {"required",Value(std::move(required))},{"additionalProperties",Value(false)}});
    };
    const auto number=Value(Value::Object{{"type",Value("number")}});
    const auto positive=Value(Value::Object{{"type",Value("integer")},{"minimum",DecI64(1)}});
    const auto scalar=Value(Value::Object{{"type",Value(Value::Array{Value("string"),Value("boolean"),Value("number")})}});
    const auto tests=Sequence(ObjectSchema({{"field",TextSchema()},{"op",Enum({Value("eq"),Value("ne"),
        Value("lt"),Value("lte"),Value("gt"),Value("gte")})},{"value",scalar}}),32);
    const auto changes=Sequence(ObjectSchema({{"field",TextSchema()},{"op",Enum({Value("set"),Value("add")})},
        {"value",number}}),48);
    const auto variables=Sequence(object({{"name",TextSchema()},{"initial",number},{"min",number},{"max",number},
        {"change",number}},{Value("name"),Value("initial"),Value("min"),Value("max")}),48);
    const auto goals=Sequence(object({{"title",TextSchema()},{"when",tests},{"require",tests}},
        {Value("title"),Value("require")}),32);
    const auto actions=Sequence(object({{"name",TextSchema()},{"cost",number},{"when",tests},{"changes",changes}},
        {Value("name"),Value("cost"),Value("changes")}),64);
    const auto replies=Sequence(object({{"text",TextSchema()},{"when",tests}},{Value("text")}),128);
    return Sequence(object({{"role",TextSchema()},{"interval",positive},
        {"budget",Value(Value::Object{{"type",Value("integer")},{"minimum",DecI64(1)},{"maximum",DecI64(8192)}})},
        {"variables",variables},{"goals",goals},{"actions",actions},{"replies",replies}},{Value("role")}),128);
}

const auto& Policies() {
    using namespace GenericWorldFields;
    static const auto fields=[] {
        const auto flag=Value(Value::Object{{"type",Value("boolean")}});
        const auto number=[](double lo,i64 hi) {
            return Value(Value::Object{{"type",Value("number")},{"minimum",sub_detail::DecF64(lo)},{"maximum",DecI64(hi)}});
        };
        Value::Array weather;
        for (const auto& [name,_] : weather_names) weather.emplace_back(name);
        return std::array<PolicyField,7>{{
            {"weather",kWeather,"天气",kBuiltinCapabilityCellularCircuit,driver::CapabilityKeys::kAtmosphereWeather,
                Enum(std::move(weather)),Value("clear")},
            {"gravity_scale",kGravityScale,"重力倍数",kBuiltinCapabilityKinematicsVitals,{},
                number(0.1,4),DecI64(1)},
            {"day_speed",kDaySpeed,"昼夜速度",kBuiltinCapabilityCellularCircuit,driver::CapabilityKeys::kAtmosphereWeather,
                number(0,20),DecI64(1)},
            {"fire_spread",kFireSpread,"野火蔓延",kBuiltinCapabilityCellularCircuit,driver::CapabilityKeys::kCellularFire,
                flag,Value(true)},
            {"mob_spawn",kMobSpawn,"生物生成",kBuiltinCapabilityEcologyCognition,{},
                flag,Value(true)},
            {"pvp_enabled",kPvpEnabled,"玩家对战",kBuiltinCapabilityCombatProjectilePortal,{},
                flag,Value(false)},
            {"residents",kResidentPolicy,"居民行为",kBuiltinCapabilityEcologyCognition,{},
                ResidentSchema(),Value(Value::Array{})},
        }};
    }();
    return fields;
}

const PolicyField* FindPolicy(std::string_view name) {
    for (const auto& field : Policies()) if (name==field.name) return &field;
    return nullptr;
}

Value DescribePolicy(const PolicyField& field) {
    auto spec=std::get<Value::Object>(field.schema.data);
    spec.emplace_back("title",Value(field.title));
    spec.emplace_back("default",field.initial);
    if (field.id==GenericWorldFields::kWeather) spec.emplace_back("enum_labels",Value(weather_names));
    return Value(std::move(spec));
}

template<class Enabled>
Value::Object PolicyProperties(Enabled enabled,bool annotated) {
    Value::Object result;
    for (const auto& field : Policies())
        if (enabled(field)) result.emplace_back(field.name,annotated ? DescribePolicy(field) : field.schema);
    return result;
}

Value::Array Materials(const LoadedWorldPackage& pkg) {
    Value::Array materials;
    if (CanEditCells(pkg))
        for (const auto& cell : package::construction::Catalog(pkg)->cells)
            if (authoring_building::UsableMaterial(cell))
                materials.emplace_back(Value::Object{{"id", DecU64(cell.id)}, {"key", Value(cell.key)},
                                                      {"name", Value(cell.name)}});
    return materials;
}

i64 MaxCells(const LoadedWorldPackage& pkg) {
    return CanEditCells(pkg) ? static_cast<i64>(JsonLimits{}.max_container_items) : 0;
}

Value PackageSchema(const LoadedWorldPackage& pkg) {
    auto params = std::get<Value::Object>(pkg.instantiation_params_schema.data);
    Value::Object shape{
        {"kind", Enum({Value("package")})}, {"title", TextSchema()}, {"summary", TextSchema()},
        {"package_id", Enum({Value(pkg.package_id)})},
        {"params", ObjectSchema(std::move(params), false)},
        {"policy", ObjectSchema(PolicyProperties([&](const auto& f){return f.Enabled(pkg);},false),false)},
        {"structures", authoring_building::Schema(Materials(pkg),pkg.dimensions)}};
    auto schema=ObjectSchema(std::move(shape));
    const auto coordinate=Value(Value::Object{{"type",Value("integer")}});
    const auto material=Value(Value::Object{{"type",Value("integer")},{"minimum",DecI64(0)},{"maximum",DecI64(65535)}});
    auto edits=Sequence(ObjectSchema({{"kind",Enum({Value("cell")})},{"x",coordinate},{"y",coordinate},
        {"z",coordinate},{"cell_id",material}}),MaxCells(pkg));
    for (auto& [key,properties] : std::get<Value::Object>(schema.data))
        if (key=="properties") {
            auto& members=std::get<Value::Object>(properties.data);
            members.emplace_back("cells",std::move(edits));
        }
    return schema;
}

// A sliced column may have air above its highest block. Return the material
// at the requested height, including buried cells, in both views and checks.
Value::Array ObserveCells(const HostedWorldSession& scene, const Value& point, bool neighbours) {
    i64 x{}, y{}, z{};
    if (!sub_detail::ReadI64Json(point, "x", x) || !sub_detail::ReadI64Json(point, "y", y) ||
        (Member(point, "z") && !sub_detail::ReadI64Json(point, "z", z)) ||
        y < 0 || y > (std::numeric_limits<int>::max)()) return {};
    const auto span = DecI64(neighbours ? 3 : 1);
    Value::Array result;
    for (const int dy : {0, 1, -1}) {
        const auto level = DecI64(y + dy);
        const auto slice = map_edits::SpatialView(scene, Value(Value::Object{
            {"x", DecI64(x)}, {"y", level}, {"z", DecI64(z)}, {"ceiling", level},
            {"width", span}, {"height", span}}));
        i64 dimensions{}, left{}, top{}, width{};
        if (!sub_detail::ReadI64Json(slice, "dimensions", dimensions) ||
            *Member(slice, "x") != DecI64(x) || *Member(slice, "y") != level ||
            *Member(slice, "z") != DecI64(z)) {
            if (!dy) return {};
            continue;
        }
        const bool volume = dimensions == 3;
        if (!sub_detail::ReadI64Json(slice, "origin_x", left) ||
            !sub_detail::ReadI64Json(slice, volume ? "origin_z" : "origin_y", top) ||
            !sub_detail::ReadI64Json(slice, "width", width) || width < 1) return {};
        const auto& ids = std::get<Value::Array>(Member(slice, "cells")->data);
        const auto& heights = std::get<Value::Array>(Member(slice, "heights")->data);
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const auto column = left + static_cast<i64>(i) % width;
            const auto row = top + static_cast<i64>(i) / width;
            const auto material = volume && heights[i] != level ? DecI64(0) : ids[i];
            result.emplace_back(Value::Object{{"x", DecI64(column)}, {"y", volume ? level : DecI64(row)},
                {"z", volume ? DecI64(row) : DecI64(0)}, {"cell_id", material}});
            if (!dy && column == x && row == (volume ? z : y)) std::swap(result.front(), result.back());
        }
        if (!volume || !neighbours) break;
    }
    return result;
}

Value VisibleActors(const WorldSnapshot& snapshot,u64 actor_id=0,u64 after=0,u64 limit=0,u64* cursor=nullptr) {
    using namespace GenericWorldFields;
    Value::Array actors;
    u64 last=0;
    for (const auto& [id, entity] : snapshot.entities) {
        if ((actor_id && id.value!=actor_id) || id.value<=after) continue;
        const auto get = [&](u32 field) {
            const auto it = entity.fields.find(field);
            return it == entity.fields.end() ? Value{} : sub_detail::PropToJson(it->second);
        };
        auto category = get(kClassTag);
        const auto* tag = std::get_if<std::string>(&category.data);
        if (!tag || (*tag != "player" && *tag != "npc" && *tag != "mob" && *tag != "boss" &&
                     *tag != "actor" && *tag != "fauna") || get(kAlive) == Value(false)) continue;
        if (cursor && *tag!="npc") continue;
        if (cursor && limit && actors.size()>=limit) {*cursor=last;break;}
        last=id.value;
        Value::Object actor{{"id",DecU64(id.value)},{"name",get(kName)},{"category",category},
            {"x",get(kPosX)},{"y",get(kPosY)},{"z",get(kPosZ)}};
        if (*tag=="npc") {
            actor.emplace_back("role",get(kSubKind));
            actor.emplace_back("trust",get(kTrustScore));
            actor.emplace_back("housed",get(kHomeValid));
            actor.emplace_back("health",get(kHp));
            const auto state=get(kResidentState);
            const auto* text=std::get_if<std::string>(&state.data);
            Value observed;
            if (text && !text->empty() && ParseJson(*text,observed)==JsonError::NONE)
                actor.emplace_back("decision",std::move(observed));
        }
        actors.emplace_back(std::move(actor));
    }
    return Value(std::move(actors));
}

Value CurrentPolicy(const HostedWorldSession& scene,const LoadedWorldPackage& pkg) {
    Value::Object values;
    const PersistentIdentity owner{View(scene).definition_session->WorldDefinition().authority};
    for (const auto& field : Policies()) {
        if (!field.Enabled(pkg)) continue;
        const auto value=View(scene).ActiveRuntime()->ReadField(owner,field.id);
        if (!value) continue;
        if (field.id==GenericWorldFields::kResidentPolicy) {
            const auto* text=std::get_if<std::string>(&value->StorageValue());
            Value decoded(Value::Array{});
            if (!text || (!text->empty() && ParseJson(*text,decoded)!=JsonError::NONE)) continue;
            values.emplace_back(field.name,std::move(decoded));
        } else values.emplace_back(field.name,Studio().EditorValue(*value));
    }
    return Value(std::move(values));
}

bool ApplyPolicy(HostedWorldSession& scene,const LoadedWorldPackage& pkg,const Value& edit,
                 Value& before,std::string& error) {
    const auto* values = Member(edit, "values");
    const auto* entries = values ? std::get_if<Value::Object>(&values->data) : nullptr;
    if (!View(scene).definition_session || !entries || entries->empty()) {
        error = "请选择世界包支持的环境法则";
        return false;
    }
    auto& session = *View(scene).definition_session;
    const PersistentIdentity owner{session.WorldDefinition().authority};
    Value::Object expectation;
    const auto schema=ObjectSchema(PolicyProperties([&](const auto& f){return f.Enabled(pkg);},false),false);
    if (!Validate(*values,schema,error)) return false;
    for (const auto& entry : *entries) {
        const auto& name=entry.first;
        const auto* field=FindPolicy(name);
        if (!field || !field->Enabled(pkg)) { error="当前世界包没有这项环境法则"; return false; }
        const auto old = session.Runtime().ReadField(owner, field->id);
        if (!old) { error = "当前世界没有环境属性 " + name; return false; }
        expectation.emplace_back(name, Studio().ExactValue(*old));
    }
    if (!Studio().MatchOrCapture(before, common_detail::MakeObject(std::move(expectation)), error)) return false;
    ActionRequest req;
    req.address = session.Runtime().GetAddress();
    req.actor = owner;
    req.rule_id = package::construction::GenericWorldRuleIds::kEnvPolicyPatch;
    std::string payload;
    if (SerializeCanonicalJson(*values, payload) != JsonError::NONE ||
        narrative::EncodeOperationParameters(Value(Value::Object{{"payload", Value(std::move(payload))}}),
                                             req.parameters) != ValueError::NONE) return false;
    std::shared_ptr<const ActionReceipt> receipt;
    const auto rc = session.SubmitAction(req, &receipt, &error);
    if (rc==ErrorCode::SUCCESS && receipt && receipt->Succeeded() && receipt->state==ActionState::COMPLETED) return true;
    if (error.empty()) error="世界包无法应用这项规则";
    return false;
}

bool CanEditCells(const LoadedWorldPackage& pkg) {
    return pkg.is_spatial && package::construction::Catalog(pkg) && Contains(pkg.capability_bindings,kBuiltinCapabilitySpatialEdit);
}

bool KnownPolicy(std::string_view name) { return FindPolicy(name)!=nullptr; }

Value Metadata(const LoadedWorldPackage& pkg) {
    Value::Array roles;
    if (package::construction::Catalog(pkg) && FindPolicy("residents")->Enabled(pkg)) {
        std::set<std::string> known;
        for (const auto& item:package::construction::Catalog(pkg)->npc_archetypes)
            if (known.insert(item.role).second)
                roles.emplace_back(Value::Object{{"id",Value(item.role)},{"name",Value(item.name)}});
    }
    Value::Object metadata{
        {"policy",Value(PolicyProperties([&](const auto& f){return f.Enabled(pkg);},true))},
        {"structures",authoring_building::Schema(Materials(pkg),pkg.dimensions,true)},
        {"cells",Value(Value::Object{{"maxItems",DecI64(MaxCells(pkg))}})}};
    if (!roles.empty()) {
        metadata.emplace_back("resident_roles",Value(std::move(roles)));
        metadata.emplace_back("resident_observations",Value(Value::Object{
            {"time",Value("integer")},{"trust",Value("integer")},{"health",Value("number")},
            {"day",Value("number")},{"housed",Value("boolean")},{"awakened",Value("boolean")},{"weather",Value("string")}}));
    }
    return Value(std::move(metadata));
}
bool ApplyEdit(HostedWorldSession& scene,const LoadedWorldPackage* pkg,const WorldCheckpoint* base,
               const Value& edit,Value& before,std::string& error) {
    if (pkg && View(scene).definition_session) {
        const auto kind=Str(edit,"kind");
        if (kind=="policy" && pkg->is_spatial) return ApplyPolicy(scene,*pkg,edit,before,error);
        if (kind=="cell" && CanEditCells(*pkg)) return map_edits::ApplyCell(scene,edit,before,error,base);
    }
    error="当前作品不支持这项编辑";
    return false;
}

Value Residents(const WorldSnapshot& state,u64 actor,u64 after,u64 limit,u64& cursor) {
    cursor=0;
    return VisibleActors(state,actor,after,limit,&cursor);
}

bool ExpandProposal(const HostedWorldSession& scene,const LoadedWorldPackage& pkg,
                    const Value& original,const Value& requested,Value::Array& changes,std::string& error) {
    const auto* policy=Member(original,"policy");
    const auto* next=Member(requested,"policy");
    if (!policy || !next || !std::holds_alternative<Value::Object>(policy->data) ||
        !std::holds_alternative<Value::Object>(next->data)) {error="缺少世界包环境设置";return false;}
    for (const auto& [key,_]:std::get<Value::Object>(policy->data)) if (!Member(*next,key)) {
        error="请明确指定新的环境值，不能直接移除 "+key;
        return false;
    }
    Value::Object modified;
    for (const auto& [key,value]:std::get<Value::Object>(next->data)) {
        const auto* prior=Member(*policy,key);
        if (!prior || Studio().Json(*prior)!=Studio().Json(value)) modified.emplace_back(key,value);
    }
    if (!modified.empty()) changes.emplace_back(Value::Object{{"kind",Value("policy")},{"values",Value(std::move(modified))}});
    const auto append_only=[&](const char* name,Value::Array& additions) {
        const auto* left=Member(original,name);
        const auto* right=Member(requested,name);
        const Value::Array empty;
        const auto* a=left?std::get_if<Value::Array>(&left->data):&empty;
        const auto* b=right?std::get_if<Value::Array>(&right->data):&empty;
        if (!a || !b || a->size()>b->size() || !std::equal(a->begin(),a->end(),b->begin(),[](const Value& x,const Value& y){
                return Studio().Json(x)==Studio().Json(y);
            })) {
            error="已有的地形和建筑属于开局记录，修改原世界请追加坐标和新的材料";
            return false;
        }
        for (auto i=a->size();i<b->size();++i) additions.push_back((*b)[i]);
        return true;
    };
    Value::Array structures,cells;
    if (!append_only("cells",cells) || !append_only("structures",structures)) return false;
    if (!structures.empty() && !authoring_building::Build(scene,Value(std::move(structures)),changes,error)) return false;
    changes.insert(changes.end(),cells.begin(),cells.end());
    const auto* preceding=Member(original,"cells");
    const auto count=preceding?std::get<Value::Array>(preceding->data).size():0;
    const auto additional=std::count_if(changes.begin(),changes.end(),[](const Value& item){return Str(item,"kind")=="cell";});
    if (count+static_cast<std::size_t>(additional)>static_cast<std::size_t>(MaxCells(pkg))) {
        error="这些地形和建筑超出世界包的开局容量";
        return false;
    }
    return true;
}

bool MatchesProposal(const HostedWorldSession& scene,const LoadedWorldPackage* pkg,const Value& edit) {
    const auto* expected=Member(edit,"expected");
    if (!pkg || !View(scene).definition_session || !expected) return false;
    const auto kind=Str(edit,"kind");
    if (kind == "cell" && CanEditCells(*pkg)) {
        const auto matches = [&](const Value& target, const Value* material) {
            const auto actual = ObserveCells(scene, target, false);
            return material && !actual.empty() && *Member(actual.front(), "cell_id") == *material;
        };
        const auto* anchor = Member(edit, "anchor");
        return matches(edit, expected) && (!anchor || matches(*anchor, Member(*anchor, "cell_id")));
    }
    if (kind == "policy") {
        const auto* values = Member(edit, "values");
        const auto* entries = values ? std::get_if<Value::Object>(&values->data) : nullptr;
        const auto* originals = std::get_if<Value::Object>(&expected->data);
        if (!entries || !originals || entries->size() != originals->size()) return false;
        const auto actual=CurrentPolicy(scene,*pkg);
        for (const auto& [key,_] : *entries) {
            const auto* previous=Member(*expected,key);
            const auto* current=Member(actual,key);
            if (!previous || !current || *current!=*previous) return false;
        }
        return true;
    }
    return false;
}

Value SpatialActions(const HostedWorldSession& world,const WorldSnapshot& state) {
    Value::Array groups;
    struct Set {std::size_t index{};bool available{};};
    std::map<const package::native_definition_detail::NativeOperationClass*,Set> directory;
    const auto controller=View(world).definition_session->WorldDefinition().authority;
    for (const auto& [id,entity]:state.entities) {
        const auto* binding=View(world).definition_session->OperationsFor(id,state);
        if (!binding) continue;
        const auto [it,added]=directory.try_emplace(binding);
        if (added) {
            Value::Array rules;
            for (const auto& [rule,operation]:binding->operations) {
                if (!Studio().InteractiveRule(world,rule)) continue;
                auto definition=narrative::class_operation_detail::OperationValue(operation.contract,false,true);
                rules.emplace_back(Value::Object{{"rule_id",Value(std::to_string(rule))},
                    {"behavior",Value(operation.behavior.id)},
                    {"capability",Value(operation.behavior.capability.resource.id)},
                    {"model",Value(operation.behavior.model.resource.id)},{"contract",std::move(definition)}});
            }
            if (rules.empty()) continue;
            it->second={groups.size(),true};
            groups.emplace_back(Value::Object{{"actors",Value(Value::Array{})},{"actions",Value(std::move(rules))}});
        }
        if (!it->second.available) continue;
        const auto field=[&](core::u32 key) {
            const auto value=entity.fields.find(key);
            if (value!=entity.fields.end()) if (const auto* text=std::get_if<std::string>(&value->second.StorageValue()))
                return *text;
            return std::string{};
        };
        auto name=field(package::ObjectMetadata::Name);
        const auto tag=field(package::ObjectMetadata::ClassTag);
        if (name.empty()) name=id.value==controller?"世界":tag;
        auto& group=std::get<Value::Object>(groups[it->second.index].data);
        auto& actors=std::get<Value::Array>(group.front().second.data);
        actors.emplace_back(Value::Object{{"id",Value(std::to_string(id.value))},{"name",Value(name)},
            {"category",Value(tag)},{"authority",Value(id.value==controller)}});
    }
    return Value(std::move(groups));
}

void Describe(const HostedWorldSession& session,const LoadedWorldPackage* pkg,const Value& request,Value::Object& result) {
    const auto* view = Member(request,"view");
    const auto* runtime = View(session).ActiveRuntime();
    const PersistentIdentity owner{View(session).definition_session->WorldDefinition().authority};
    if (const auto time = runtime->ReadField(owner, GenericWorldFields::kDayTime))
        result.emplace_back("day_time", Studio().EditorValue(*time));
    auto area=map_edits::SpatialView(session,view ? *view : Value{});
    auto* spatial=std::get_if<Value::Object>(&area.data);
    const bool available=pkg && spatial && Studio().Supported(*pkg);
    if (spatial) {
        auto metadata=available?Studio().Metadata(*pkg):Value(Value::Object{});
        if (!Member(metadata,"editor") && View(session).native_extensions)
            if (const auto* source=View(session).native_extensions->Owner("studio",extension_id))
                std::get<Value::Object>(metadata.data).emplace_back("editor",Value(source->Route()));
        spatial->emplace_back("authoring",std::move(metadata));
    }
    result.emplace_back("policy",available ? CurrentPolicy(session,*pkg) : Value(Value::Object{}));
    const auto state=runtime->FilteredSnapshot(View(session).SnapshotFilter());
    result.emplace_back("entities",VisibleActors(state));
    result.emplace_back("action_sets",SpatialActions(session,state));
    result.emplace_back("spatial",std::move(area));
    bool intent{};
    if (available && CanEditCells(*pkg) && view && common_detail::ReadBool(request,"intent_only",intent) && intent)
        result.emplace_back("observed_cells",Value(ObserveCells(session,*view,true)));
}

bool ApplyOpening(package::WorldPackageInstantiationResult& instance, const LoadedWorldPackage& pkg,
                  const Value& opening,
                  std::string& error, Value* nearby_structures) {
    const auto* structures = Member(opening, "structures");
    const auto* policy = Member(opening, "policy");
    if (!structures || !policy || !instance.session || !instance.shared_state) {
        error = "世界包初始设置不完整";
        return false;
    }
    const auto workspace=Studio().NewScene();
    auto& initial=*workspace;
    View(initial).definition_session = std::move(instance.session);
    View(initial).projection = instance.projection;
    View(initial).generic_shared = instance.shared_state;
    Value::Array edits;
    const auto* values = std::get_if<Value::Object>(&policy->data);
    if (!values || !values->empty())
        edits.emplace_back(Value::Object{{"kind", Value("policy")}, {"values", *policy}});
    // Build and apply only on the unpublished instance. An invalid footprint
    // or rejected mutation discards the entire new instance.
    if (nearby_structures) {
        *nearby_structures = *structures;
        if (!authoring_building::PlaceNearby(initial, *nearby_structures, error)) return false;
        structures = nearby_structures;
    }
    if (!authoring_building::Build(initial, *structures, edits, error)) return false;
    for (const auto& edit : edits) {
        Value before;
        if (!ApplyEdit(initial, &pkg, nullptr, edit, before, error)) {
            if (error.empty()) error = "无法应用世界包初始设置";
            return false;
        }
    }
    // Explicit terrain changes follow generated buildings. A cell already
    // equal to its authored value (e.g. an empty cell) needs no operation.
    if (const auto* cells=Member(opening,"cells")) {
        const auto* list=std::get_if<Value::Array>(&cells->data);
        if (!list || list->size()>static_cast<std::size_t>(MaxCells(pkg))) {
            error="开局方块列表超出此作品允许的范围"; return false;
        }
        for (const auto& cell : *list) {
            std::string kind;
            u64 desired{};
            if (!ReadString(cell,"kind",kind) || kind!="cell" || !Member(cell,"z") ||
                !ReadU64Json(cell,"cell_id",desired)) {
                error="开局方块缺少坐标或材料";
                return false;
            }
            const auto here=ObserveCells(initial,cell,false);
            if (!here.empty() && *Member(here.front(),"cell_id")==DecU64(desired)) continue;
            Value before;
            if (!ApplyEdit(initial,&pkg,nullptr,cell,before,error)) return false;
        }
    }
    instance.session = std::move(View(initial).definition_session);
    return true;
}

Value Defaults() {
    return Value(Value::Object{{"policy",Value(Value::Object{})},{"structures",Value(Value::Array{})}});
}
void CatalogOptions(const LoadedWorldPackage& pkg,Value::Object& result) {
    result.emplace_back("materials",Value(Materials(pkg)));
}
bool Adjust(Value& proposal,Value& placed) {
    if (placed==*Member(proposal,"structures")) return false;
    const auto summary=Str(proposal,"summary")+" 已根据地形调整建筑位置。";
    for (auto& [key,value]:std::get<Value::Object>(proposal.data)) {
        if (key=="structures") value=std::move(placed);
        else if (key=="summary") value=Value(summary);
    }
    return true;
}
bool Patch(Value& source,const Value& edit,std::string& error) {
    using namespace opening_value;
    using sub_detail::ReadI64Json;
    auto* opening=Field(source,"opening");
    if (!opening) opening=&Put(source,"opening",Value(Value::Object{
        {"policy",Value(Value::Object{})},{"structures",Value(Value::Array{})}}));
    auto* policy=Field(*opening,"policy");
    if (!policy || !std::holds_alternative<Value::Object>(policy->data) || !Member(*opening,"structures"))
        return Fail(error,"世界包开局缺少环境或建筑数据");
    const auto kind=Text(edit,"kind");
    if (kind=="policy") {
        const auto* values=Member(edit,"values");
        const auto* changes=values ? std::get_if<Value::Object>(&values->data) : nullptr;
        if (!changes || changes->empty()) return Fail(error,"缺少要修改的环境设置");
        for (const auto& [name,item] : *changes) {
            if (!KnownPolicy(name)) return Fail(error,"未识别的开局环境设置");
            Put(*policy,name,item);
        }
        return true;
    }
    if (kind!="cell") return Fail(error,"世界包开局仅接受环境和方块编辑");
    auto* cells=Field(*opening,"cells");
    if (!cells) cells=&Put(*opening,"cells",Value(Value::Array{}));
    auto* rows=std::get_if<Value::Array>(&cells->data);
    if (!rows) return Fail(error,"开局方块数据无效");
    Value::Object cell{{"kind",Value("cell")}};
    for (const auto* key : {"x","y","z","cell_id"}) {
        i64 n{};
        if (!ReadI64Json(edit,key,n) || !std::in_range<std::int32_t>(n) ||
            (std::string_view(key)=="cell_id" && !std::in_range<std::uint16_t>(n)))
            return Fail(error,"开局方块需要有效的坐标和材料");
        cell.emplace_back(key,DecI64(n));
    }
    // Retain the order of explicit removals and placements. Precondition
    // snapshots and selection anchors belong only to the original edit.
    rows->emplace_back(std::move(cell));
    return true;
}

} // namespace

void Projected(RuntimeWorld&,const kernel::WorldSnapshot&);
external::WorldHttpApiResponse Coordinate(WorldOperation&);

} // namespace worldloom::apps::construction

namespace worldloom::apps {
const StudioExtension& ConstructionStudioExtension() {
    namespace adapter=worldloom::apps::construction;
    static const StudioExtension extension{package::construction::extension_id,
        adapter::PackageSchema,adapter::Metadata,adapter::CatalogOptions,adapter::Adjust,adapter::Defaults,adapter::Patch,
        adapter::ApplyOpening,adapter::ApplyEdit,adapter::ExpandProposal,adapter::MatchesProposal,
        adapter::Describe,adapter::Residents,"resident",adapter::Projected,adapter::Coordinate};
    return extension;
}
} // namespace worldloom::apps
