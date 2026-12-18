#include "play/imports.hpp"
#include <worldloom/sdk/v1/agent.hpp>
#include "navigation.hpp"
#include <worldloom/package/objective.hpp>
#include <algorithm>
#include <cmath>
#include <thread>

namespace worldloom::apps::construction {
namespace {
using namespace core;
using namespace kernel;
using namespace agent_reply;
using namespace package::construction::GenericWorldFields;
using sub_detail::DecF64;
using sub_detail::DecI64;
using sub_detail::DecU64;

template<typename T>
T Field(const WorldSnapshot& state, PersistentIdentity id, u32 field, T default_value = {}) {
    const auto property = state.ReadField(id,field);
    if (property) {
        if (const auto* value = std::get_if<T>(&property->StorageValue())) return *value;
    }
    return default_value;
}

struct Player {
    PersistentIdentity id{};
    std::string name;
    double x{}, y{}, z{}, health{};
    bool alive{};
    i64 pick{};
    Value::Array inventory;
    std::map<std::string,PropertyValue> measurements;

    Value Describe(bool own) const {
        if (!id.IsValid()) return {};
        Value::Object values;
        if (own) for (const auto& [field,value]:measurements) {
            if (const auto* n=std::get_if<i64>(&value.StorageValue())) values.emplace_back(field,DecI64(*n));
            else if (const auto* x=std::get_if<double>(&value.StorageValue())) values.emplace_back(field,DecF64(*x));
        }
        return Value(Value::Object{{"id",DecU64(id.value)},{"name",Value(name)},{"measurements",Value(std::move(values))},
            {"x",DecF64(x)},{"y",DecF64(y)},{"z",DecF64(z)},{"hp",DecF64(health)},
            {"alive",Value(alive)},{"inventory",own ? Value(inventory) : Value{}}});
    }
};

struct SpatialOutcome {
    Value source;
    std::string quantity,comparison;
    u64 item{};

    bool Read(const Value& spec) {
        const auto* fields=std::get_if<Value::Object>(&spec.data);
        if (!fields || !Member(spec,"value")) return false;
        for (const auto& [key,_]:*fields) if (key!="field" && key!="item_id" && key!="op" && key!="value" &&
                                               key!="tolerance") return false;
        quantity=Text(spec,"field");
        comparison=Text(spec,"op");
        if (Member(spec,"item_id")) {
            if (Member(spec,"field") || !sub_detail::ReadU64Json(spec,"item_id",item) || !item || item>65535) return false;
        } else if (quantity.empty() || !Stats().contains(quantity)) return false;
        source=spec;
        return true;
    }

    static const std::map<std::string,u32>& Stats() {
        static const std::map<std::string,u32> fields{{"hp",kHp},{"max_hp",kMaxHp},{"mana",kMana},
            {"max_mana",kMaxMana},{"hunger",kHunger},{"breath",kBreath},{"experience",kXp},
            {"level",kLevel},{"currency",kCurrencyCopper},{"tool_power",kPickPower}};
        return fields;
    }

    std::optional<bool> Assess(const Player& actor,Value& detail) const {
        PropertyValue actual;
        if (item) {
            i64 count{};
            for (const auto& line:actor.inventory) {
                u64 entry{};
                i64 amount{};
                if (!sub_detail::ReadU64Json(line,"item_id",entry) || entry!=item) continue;
                if (!sub_detail::ReadI64Json(line,"count",amount) || amount<0 ||
                    count>(std::numeric_limits<i64>::max)()-amount) return {};
                count+=amount;
            }
            actual=PropertyValue(count);
        } else {
            const auto found=actor.measurements.find(quantity);
            if (found==actor.measurements.end()) return {};
            actual=found->second;
        }
        const auto result=package::Objective::Compare(actual,source,comparison);
        if (!result) return {};
        const auto value=std::holds_alternative<i64>(actual.StorageValue())?DecI64(std::get<i64>(actual.StorageValue())):
            DecF64(std::get<double>(actual.StorageValue()));
        detail=Value(Value::Object{{"condition",source},{"actual",value},{"satisfied",Value(result->satisfied)},
            {"distance",DecF64(result->distance)}});
        return result->satisfied;
    }
};

Player Observe(const RuntimeWorld& world, const WorldSnapshot& state, const std::string& name) {
    Player player;
    for (const auto& [id,entity] : state.entities) {
        if (Field<std::string>(state,id,kClassTag)!="player" || Field<std::string>(state,id,kName)!=name) continue;
        player.id = id;
        player.name = name;
        player.alive = Field<bool>(state,id,kAlive);
        player.health = Field<double>(state,id,kHp);
        player.pick = Field<i64>(state,id,kPickPower,1);
        for (const auto& [label,property]:SpatialOutcome::Stats()) {
            const auto found=entity.fields.find(property);
            if (found!=entity.fields.end() && found->second.IsNumeric()) player.measurements.emplace(label,found->second);
        }
        if (const auto* live = View(world).kinematics.FindActor(id.value)) {
            player.x = live->pos.x;
            player.y = live->pos.y;
            player.z = live->pos.z;
        } else {
            player.x = Field<double>(state,id,kPosX);
            player.y = Field<double>(state,id,kPosY);
            player.z = Field<double>(state,id,kPosZ);
        }
        break;
    }
    if (!player.id.IsValid() || !state.relations.IsPresent() || !state.relations.Get()) return player;
    const auto& catalog = *package::construction::Context(View(world).generic_shared)->catalog;
    for (const auto& [rid,fact] : state.relations.Get()->facts) {
        if (kernel::RelationModel::Query(*state.relations.Get(),rid,state.time).status!=kernel::RelationQueryStatus::ACTIVE ||
            fact.spec.type.type_id != package::construction::GenericWorldRelations::kRelContains.type_id) continue;
        PersistentIdentity holder{}, item{};
        for (const auto& end : fact.spec.endpoints) {
            if (end.role_id == 1) holder = end.entity;
            if (end.role_id == 2) item = end.entity;
        }
        if (holder != player.id || !item.IsValid()) continue;
        const auto id = Field<i64>(state,item,kItemId);
        const auto count = Field<i64>(state,item,kItemCount);
        if (id < 1 || id > 65535 || count < 1) continue;
        const auto* def = catalog.FindItem(static_cast<std::uint16_t>(id));
        if (!def) continue;
        player.inventory.emplace_back(Value::Object{{"item_id",DecI64(id)},{"name",Value(def->name)},
                                                     {"count",DecI64(count)}});
    }
    return player;
}

struct Party {
    Player player;
    Player companion;
    int dimensions{};
};

Party ObserveParty(const RuntimeWorld& world, const std::string& owner, const std::string& partner) {
    const auto state = View(world).ActiveRuntime()->FilteredSnapshot(View(world).SnapshotFilter());
    return {Observe(world,state,owner),Observe(world,state,partner),View(world).projection->Dimensions()};
}

Value::Array Operations(const RuntimeWorld& world,const Player& actor) {
    Value::Array result;
    if (!actor.id.IsValid() || !View(world).definition_session) return result;
    const auto state=View(world).ActiveRuntime()->FilteredSnapshot(View(world).SnapshotFilter());
    const auto* owner=View(world).definition_session->OperationsFor(actor.id,state);
    if (!owner) return result;
    using namespace package::construction::GenericWorldRuleIds;
    for (const auto& [id,op]:owner->operations) {
        if (View(world).extension_schedule.contains(id) || View(world).generic_shared->author_operations.contains(id)) continue;
        auto commands=package::construction::GenericWorldRuleIds::Options(id,actor.alive);
        result.emplace_back(Value::Object{{"rule_id",Value(std::to_string(id))},{"action_type",Value(op.behavior.id)},
            {"capability",Value(op.behavior.capability.resource.id)},{"model",Value(op.behavior.model.resource.id)},
            {"commands",Value(std::move(commands))},
            {"contract",narrative::class_operation_detail::OperationValue(op.contract,false,true)}});
    }
    return result;
}

Value Command(std::string type, Value::Object payload = {}) {
    payload.emplace_back("op",Value(type));
    return Value(Value::Object{{"action_type",Value(type)},{"payload",Value(std::move(payload))}});
}

struct Step {
    Value command;
    std::string note;
    std::string error;
};

Step Move(const RuntimeWorld& world,const Player& actor,const Value& order) {
    auto pose=navigation::Pose(world,actor.id.value);
    if (!actor.alive || !pose || !pose->alive) return {{},{},"角色当前无法移动"};
    const auto action=Text(order,"op");
    navigation::Stride stride;
    std::string note;
    if (action=="stride") {
        if (!navigation::ReadStride(order,pose->is_3d,stride)) return {{},{},"移动参数无效"};
        note=stride.jump?"跳跃":stride.drop?"下落":"移动";
    } else if (action=="left") {stride.x=-1;note="向左走";}
    else if (action=="right") {stride.x=1;note="向右走";}
    else if (action=="forward" && pose->is_3d) {stride.z=-1;note="向前走";}
    else if (action=="back" && pose->is_3d) {stride.z=1;note="向后走";}
    else return {{},{},"当前角色没有这种移动方式"};
    navigation::Advance(*pose,world,stride);
    if (std::hypot(pose->pos.x-actor.x,pose->pos.y-actor.y,pose->pos.z-actor.z)<.0001 && action!="stride")
        return {{},{},"当前位置无法向该方向移动"};
    return {Command("move",{{"x",DecF64(pose->pos.x)},{"y",DecF64(pose->pos.y)},{"z",DecF64(pose->pos.z)},
        {"vx",DecF64(pose->vel.x)},{"vy",DecF64(pose->vel.y)},{"vz",DecF64(pose->vel.z)},{"grounded",Value(pose->on_ground)}}),
        std::move(note),{}};
}

bool ArrivalAction(const RuntimeWorld& world,const Player& actor,const navigation::Destination& goal,
                   std::string& issue,std::string* title=nullptr) {
    if (goal.outcome) {
        SpatialOutcome outcome;
        Value measured;
        if (!outcome.Read(*goal.outcome) || !outcome.Assess(actor,measured)) {
            issue="请选择可读取的角色指标或物品数量，并提供相应的数值比较";
            return false;
        }
    }
    if (!goal.arrival) return true;
    const auto& order=*goal.arrival;
    const auto* payload=Member(order,"payload");
    const auto id=Text(order,"rule_id");
    const auto options=Operations(world,actor);
    const auto at=std::find_if(options.begin(),options.end(),[&](const auto& item){return Text(item,"rule_id")==id;});
    if (at==options.end() || !payload || !std::holds_alternative<Value::Object>(payload->data)) {
        issue="角色不具备指定的抵达行动";
        return false;
    }
    const auto verb=Text(*payload,"op");
    if (verb=="join" || verb=="move") {
        issue="抵达行动不能指定加入和移动";
        return false;
    }
    if (title) *title=Text(*at,"action_type");
    const auto* command=package::construction::GenericWorldRuleIds::FindCommand(verb);
    if (command && command->label) {
        if (std::to_string(command->rule)!=id || (goal.cell && !command->cell)) {
            issue="抵达行动与选定的行为或地块类型不符";
            return false;
        }
        if (title) *title=command->label;
    } else if (goal.cell && !command && verb.empty()) {
        issue="请指定地块交互的操作名称";
        return false;
    }
    return true;
}

Value DestinationCommand(const Value& original,const navigation::Landmark* cell,bool volume) {
    Value result=original;
    if (!cell) return result;
    for (auto& [key,value]:std::get<Value::Object>(result.data)) if (key=="payload") {
        auto& fields=std::get<Value::Object>(value.data);
        fields.emplace_back("x",DecI64(cell->position.x));
        fields.emplace_back("y",DecI64(cell->position.y));
        if (volume) fields.emplace_back("z",DecI64(cell->position.z));
    }
    return result;
}

Step Next(const RuntimeWorld& world,const Player& actor,const Value& order) {
    const auto action=Text(order,"op");
    if (action=="perform") {
        const auto actions=Operations(world,actor);
        const auto id=Text(order,"rule_id");
        const auto found=std::find_if(actions.begin(),actions.end(),[&](const Value& item){return Text(item,"rule_id")==id;});
        const auto* payload=Member(order,"payload");
        if (found==actions.end() || !payload || !std::holds_alternative<Value::Object>(payload->data))
            return {{},{},"此角色没有请求的行动或缺少行动参数"};
        if (Text(*payload,"op")=="join" || Text(*payload,"op")=="move")
            return {{},{},"角色加入与移动需要使用相应的控制操作"};
        Value::Object command{{"rule_id",Value(id)},{"payload",*payload}};
        if (const auto* target=Member(order,"target_id")) command.emplace_back("target_id",*target);
        return {Value(std::move(command)),Text(*found,"action_type"),{}};
    }
    if (action=="stop") return {{},"已停下",{}};
    return Move(world,actor,order);
}


class Actions final:public ParticipantActions {
    Party party;
public:
    void Observe(const RuntimeWorld& world,const std::string& owner,const std::string& partner) override {
        party=ObserveParty(world,owner,partner);
    }
    PersistentIdentity Identity(bool owner) const override {
        return owner?party.player.id:party.companion.id;
    }
    void Describe(const RuntimeWorld* session,bool own,Value::Object& extra) const override {
        extra.emplace_back("player",party.player.Describe(own));
        extra.emplace_back("companion",party.companion.Describe(!own));
        if (session) extra.emplace_back("operations",Value(Operations(*session,own?party.player:party.companion)));
    }
    bool Accepts(const RuntimeWorld& session,bool owner,const Value& goal,std::string& issue) const override {
        navigation::Destination destination;
        return navigation::ReadDestination(goal,party.dimensions==3,destination) &&
            !(destination.follow && owner) && ArrivalAction(session,owner?party.player:party.companion,destination,issue);
    }
    ServiceResult Query(RuntimeWorld&,const Value&,bool,std::shared_ptr<std::atomic_bool>,const AgentReply&) const override;
    ServiceResult Execute(AgentTurn turn) override;
};

ServiceResult Actions::Query(RuntimeWorld& world,const Value& query,bool own,
    std::shared_ptr<std::atomic_bool> cancellation,const AgentReply& result) const {
    auto* session=&world;
    const auto* params=std::get_if<Value::Object>(&query.data);
    const auto* selection=Member(query,"cells");
    navigation::CellQuery filter;
    if (!params || params->size()!=1 || !selection || !navigation::ReadTarget(*selection,party.dimensions==3,filter))
        return Fail(400,"请用 query.cells 指定观察范围与地块条件");
    const auto& actor=own?party.player:party.companion;
    if (!actor.id.IsValid() || !actor.alive) return Fail(409,"当前没有可以观察附近的角色","actor_unavailable");
    const auto pose=navigation::Pose(*session,actor.id.value);
    if (!pose) return Fail(409,"当前无法读取角色位置","movement_unavailable");
    auto seen=navigation::Discover(*session,*pose,filter,actor.pick,cancellation.get());
    if (cancellation && cancellation->load()) return Fail(409,"已取消观察","cancelled");
    Value::Array items;
    for (auto& match:seen.items) items.push_back(std::move(match.description));
    const auto note="观察到 "+std::to_string(items.size())+" 处匹配地块";
    return result(note,{{"cells",Value(std::move(items))},{"truncated",Value(seen.truncated)},
        {"within",DecU64(filter.within)},{"observer",DecU64(actor.id.value)}});
}

ServiceResult Actions::Execute(AgentTurn turn) {
    auto& [session,lock,request,owner,partner,op,key,lease,takeover,replans,connection,
        active_lease,available,cancel,start,observe,send,progress,result]=turn;
    if (!takeover && !party.companion.id.IsValid()) return Fail(409,"请先邀请队友","companion_required");
    const auto* goal=Member(request,"goal");
    if ((op=="plan" && !goal) || (goal && (Member(request,"actions") || (op=="act" && Text(request,"strategy")!="goal"))) ||
        (!goal && (Member(request,"max_actions") || Member(request,"strategy"))))
        return Fail(400,"请单独指定目标坐标或行动列表");
    Value::Array actions;
    if (!goal) {
        const auto* list=Member(request,"actions");
        const auto* rows=list ? std::get_if<Value::Array>(&list->data) : nullptr;
        if (!rows || rows->empty() || rows->size()>32) return Fail(400,"请指定 1 至 32 项动作");
        for (const auto& row:*rows) {
            const auto action=Text(row,"op");
            if (action.empty()) return Fail(400,"空间行动需要明确的 op");
            if (party.dimensions==2 && (action=="forward" || action=="back"))
                return Fail(400,"二维世界请使用向左走或向右走");
            if (action=="stride") {
                navigation::Stride stride;
                if (!navigation::ReadStride(row,party.dimensions==3,stride)) return Fail(400,"移动参数无效");
            }
            actions.push_back(row);
        }
    }
    if (actions.size()==1 && Text(actions.front(),"op")=="stop") {
        cancel();
        return result("已停下",{{"actions",Value(Value::Array{Value("stop")})},{"steps",DecI64(1)}});
    }
    auto job=start();
    if (!job) return Fail(409,"已有任务在执行，可先取消","task_pending");
    const auto cancelled=[] { return Fail(409,"任务已取消","cancelled"); };
    Value::Array completed;
    std::string summary;
    const auto identity=takeover ? party.player.id : party.companion.id;
    const auto stop_at=[&](ServiceResult failure) {
        if (completed.empty()) return failure;
        return Reply({{"world_key",Value(key)},{"steps",DecU64(completed.size())},{"complete",Value(false)},
            {"actions",Value(std::move(completed))},{"stopped",Value(failure.code)},
            {"replans",DecU64(job->replans)},{"evaluated",DecU64(job->evaluations)},
            {"summary",Value("任务中断 · "+failure.error)}});
    };
    const auto reobserve=[&]()->ServiceResult {
        session=nullptr;
        if (job->cancelled.load() || (takeover && active_lease()!=lease)) return cancelled();
        if (!available()) return Fail(503,"世界暂不可用","world_unavailable");
        if (auto current=observe();current.status!=200) return current;
        if (job->cancelled.load() || (takeover && active_lease()!=lease) || (job->connection && connection!=job->connection))
            return cancelled();
        if ((takeover ? party.player : party.companion).id!=identity) return Fail(409,"当前角色已变化","actor_changed");
        return {200,{},{},{}};
    };
    if (goal) {
        navigation::Destination destination;
        u64 limit=1;
        if (!navigation::ReadDestination(*goal,party.dimensions==3,destination) ||
            (Member(request,"max_actions") && (op!="act" || !sub_detail::ReadU64Json(request,"max_actions",limit) || !limit || limit>32)))
            return Fail(400,"请选择一个位置或可见地块目标，指定有效半径、行动和规划预算");
        if (destination.follow && takeover) return Fail(400,"跟随玩家时需要使用独立队友");
        Value plan,metric;
        std::optional<SpatialOutcome> requirement;
        if (destination.outcome && !requirement.emplace().Read(*destination.outcome))
            return Fail(400,"目标完成条件无效");
        u64 remaining{};
        const auto finish=[&](bool reached,std::string reason,std::string message) {
            Value::Object extra{{"strategy",Value("goal")},{"complete",Value(reached)},{"steps",DecU64(completed.size())},
                {"actions",Value(std::move(completed))},{"reason",Value(std::move(reason))},{"remaining",DecU64(remaining)},
                {"evaluated",DecU64(job->evaluations)},{"replans",DecU64(job->replans)}};
            if (Member(metric,"actual")) extra.emplace_back("progress_metric",metric);
            if (const auto* cell=Member(plan,"cell")) extra.emplace_back("selected_cell",*cell);
            if (Member(plan,"actions")) extra.emplace_back("plan",std::move(plan));
            return result(std::move(message),std::move(extra));
        };
        const auto ready=[&] {
            return job->replans<replans && job->evaluations<destination.evaluations &&
                job->dispatched<limit && job->dispatched<destination.depth;
        };
        const auto& current=takeover?party.player:party.companion;
        const auto at_goal=[&]()->std::optional<ServiceResult> {
            if (!requirement) return {};
            const auto done=requirement->Assess(current,metric);
            if (!done) return stop_at(Fail(409,"无法读取当前角色的完成条件","observation_lost"));
            if (!*done) return {};
            remaining=0;
            const bool before=completed.empty();
            return finish(true,before?"already_met":"reached",before?"当前已达到目标":"已达到选定的结果目标");
        };
        for (;;) {
            if (auto reached=at_goal()) return *reached;
            const auto pose=navigation::Pose(*session,identity.value);
            if (!pose || !pose->alive) return stop_at(Fail(409,"角色当前无法移动","movement_unavailable"));
            std::string error,action_title;
            if (!ArrivalAction(*session,current,destination,error,&action_title))
                return stop_at(Fail(400,error,"invalid_arrival"));
            if (destination.follow) {
                if (!party.player.alive || !party.player.id.IsValid())
                    return finish(false,"waiting_for_condition","等待玩家可以行动");
                destination.x=party.player.x;
                destination.y=party.player.y;
                destination.z=party.player.z;
            }
            auto horizon=destination;
            horizon.evaluations-=job->evaluations;
            horizon.depth-=job->dispatched;
            if (destination.arrival) --horizon.depth;
            const auto boundary=View(*session).ActiveRuntime()->GetRevision();
            navigation::Sight targets;
            if (destination.cell)
                targets=navigation::Discover(*session,*pose,*destination.cell,current.pick,&job->cancelled);
            if (job->cancelled.load()) return stop_at(cancelled());
            auto search=navigation::Plan(*session,*pose,horizon,std::move(targets));
            if (!search) return stop_at(Fail(409,"无法读取附近地形","movement_unavailable"));
            session=nullptr;
            lock.unlock();
            auto route=search(job->cancelled);
            lock.lock();
            if (auto status=reobserve();status.status!=200) return stop_at(std::move(status));
            u64 evaluated{};
            if (!sub_detail::ReadU64Json(route.description,"evaluated",evaluated) || evaluated>horizon.evaluations)
                return stop_at(Fail(409,"无法确定实际搜索量","invalid_plan"));
            job->evaluations+=evaluated;
            if (!current.alive) return stop_at(Fail(409,"角色当前无法移动","movement_unavailable"));
            if (std::hypot(current.x-pose->pos.x,current.y-pose->pos.y,current.z-pose->pos.z)>0.25 ||
                (Member(request,"expected_revision") && View(*session).ActiveRuntime()->GetRevision()!=boundary)) {
                if (!ready() || Member(request,"expected_revision"))
                    return stop_at(Fail(409,"规划时角色或世界发生变化","pose_changed"));
                ++job->replans;
                continue;
            }
            plan=std::move(route.description);
            auto& report=std::get<Value::Object>(plan.data);
            report.emplace_back("revision",Value(std::to_string(boundary)));
            const auto* point=route.selected?&*route.selected:nullptr;
            if (!route.reached || (destination.cell && !point)) {
                remaining=0;
                const auto why=Text(plan,"reason");
                return finish(false,why,why=="not_observed"?"所选范围中看不到匹配的地块":
                    "当前视野和预算内没有找到完整路线");
            }
            const double x=point?point->position.x+.5:destination.x;
            const double y=point?point->position.y+.5:destination.y;
            const double z=point && party.dimensions==3?point->position.z+.5:destination.z;
            const auto arrived=[&] {
                if (destination.follow)
                    return current.id==identity && current.alive && party.player.alive &&
                        std::hypot(current.x-party.player.x,current.y-party.player.y,
                            party.dimensions==3?current.z-party.player.z:0.)<=destination.radius;
                return current.id==identity && current.alive &&
                    std::hypot(current.x-x,current.y-y,party.dimensions==3?current.z-z:0.)<=destination.radius;
            };
            const auto shifted=[&] {
                return destination.follow && (!party.player.alive ||
                    std::hypot(x-party.player.x,y-party.player.y,party.dimensions==3?z-party.player.z:0.)>destination.radius*.5);
            };
            const auto present=[&] {
                if (!point) return true;
                const auto position=navigation::Pose(*session,identity.value);
                return position && navigation::InSight(*session,*position,*destination.cell,current.pick,*point);
            };
            if (!present()) {
                if (!ready()) return finish(false,"target_changed","地块发生变化或已超出观察范围");
                ++job->replans;
                continue;
            }
            if (destination.arrival) {
                const auto command=DestinationCommand(*destination.arrival,point,party.dimensions==3);
                for (auto& [key_name,part]:report) if (key_name=="actions") {
                    std::get<Value::Array>(part.data).emplace_back(Value::Object{{"title",Value(action_title)},
                        {"action",command},{"x",DecF64(x)},{"y",DecF64(y)},{"z",DecF64(z)}});
                }
                Set(report,"reason",Value("found"));
            }
            const auto& path=std::get<Value::Array>(Member(plan,"actions")->data);
            remaining=path.size();
            if (auto reached=at_goal()) return *reached;
            if (arrived() && !destination.arrival) {
                remaining=0;
                if (requirement) return finish(false,"waiting_for_condition","已到达，等待角色指标满足要求");
                if (destination.maintain) return finish(false,"waiting_for_condition","已在玩家附近，继续跟随");
                return finish(true,"already_met","已到达目的地");
            }
            if (op=="plan") return finish(false,"found","找到 "+std::to_string(path.size())+" 步行动");
            bool moved_target=false;
            for (std::size_t i=0;i<path.size();++i) {
                if (i) {
                    session=nullptr;
                    lock.unlock();
                    std::this_thread::yield();
                    lock.lock();
                    if (auto status=reobserve();status.status!=200) return stop_at(std::move(status));
                }
                if (!current.alive || job->cancelled.load()) return stop_at(cancelled());
                if (auto reached=at_goal()) return *reached;
                if (shifted()) {moved_target=true;break;}
                const auto* order=Member(path[i],"action");
                if (!order) return stop_at(Fail(409,"规划结果缺少动作","invalid_plan"));
                const bool final_action=Text(*order,"op")=="perform";
                if (final_action && !arrived()) break;
                if ((final_action || arrived()) && !present()) {moved_target=true;break;}
                if (job->dispatched>=limit || job->dispatched>=destination.depth)
                    return finish(false,"action_limit","本次可执行的行动数已用完");
                const auto step=Next(*session,current,*order);
                if (!step.error.empty()) return stop_at(Fail(409,step.error,"action_rejected"));
                if (std::holds_alternative<std::monostate>(step.command.data)) break;
                if (auto done=send(step.command,takeover ? owner : partner);done.status!=200) return stop_at(std::move(done));
                completed.emplace_back(final_action?action_title:Text(*order,"op"));
                job->dispatched=completed.size();
                progress(completed);
                --remaining;
                if (auto reached=at_goal()) return *reached;
                if (final_action && requirement) return finish(false,"outcome_pending","已执行 "+action_title+"，所选指标尚未达到目标");
                if (final_action) return finish(true,"performed","已到达并执行 "+action_title);
                if (job->cancelled.load() || (takeover && active_lease()!=lease) || current.id!=identity)
                    return stop_at(cancelled());
                if (arrived()) {
                    if (!present()) {moved_target=true;break;}
                    if (!destination.arrival) {
                        remaining=0;
                        if (requirement) return finish(false,"waiting_for_condition","已到达，等待角色指标满足要求");
                        if (destination.maintain) return finish(false,"waiting_for_condition","已在玩家附近，继续跟随");
                        return finish(true,"reached","已到达目的地，共移动 "+std::to_string(job->dispatched)+" 步");
                    }
                    remaining=1;
                    i=path.size()-2;
                }
                if (job->dispatched>=limit || job->dispatched>=destination.depth)
                    return finish(false,"action_limit",arrived()?"已进入范围，下一步执行 "+action_title:
                        "已移动 "+std::to_string(job->dispatched)+" 步，尚未进入到达范围");
                if (arrived()) continue;
                double px{},py{},pz{};
                if (!sub_detail::ReadF64Json(path[i],"x",px) || !sub_detail::ReadF64Json(path[i],"y",py) ||
                    !sub_detail::ReadF64Json(path[i],"z",pz) || std::hypot(current.x-px,current.y-py,current.z-pz)>0.5) break;
            }
            if (!ready()) return finish(false,moved_target?"target_changed":"route_changed",
                moved_target?(destination.follow?"玩家位置已变化":"地块发生变化或被遮挡"):"实际位置偏离路线，尚未到达目的地");
            ++job->replans;
        }
    }
    for (const auto& order : actions) {
        const auto action=Text(order,"op");
        if (!completed.empty()) {
            // Each step gets a new, separately revocable authorization boundary.
            // Never keep a session pointer across an unlocked interval.
            session=nullptr;
            lock.unlock();
            std::this_thread::yield();
            lock.lock();
            if (auto current=reobserve();current.status!=200) return stop_at(std::move(current));
        }
        if (job->cancelled || !available()) return stop_at(cancelled());
        if (takeover && lease!=active_lease()) return stop_at(cancelled());
        if (job->connection && connection!=job->connection) return stop_at(cancelled());
        const auto& actor=takeover ? party.player : party.companion;
        if (actor.id!=identity || !actor.id.IsValid()) return stop_at(Fail(409,"当前角色已变化","actor_changed"));
        const auto step=Next(*session,actor,order);
        if (!step.error.empty()) return stop_at(Fail(409,step.error,"action_rejected"));
        if (!std::holds_alternative<std::monostate>(step.command.data)) {
            if (auto done=send(step.command,takeover ? owner : partner); done.status!=200) return stop_at(std::move(done));
        }
        completed.emplace_back(action);
        job->dispatched=completed.size();
        progress(completed);
        if (!summary.empty()) summary+="，";
        summary+=step.note;
        if (action=="stop") break;
    }
    Value::Object extra{{"complete",Value(true)},{"steps",DecU64(completed.size())},{"actions",Value(std::move(completed))}};
    return result(std::move(summary),std::move(extra));
}

} // namespace

std::unique_ptr<ParticipantActions> NewAgent() {return std::make_unique<Actions>();}
} // namespace worldloom::apps::construction
