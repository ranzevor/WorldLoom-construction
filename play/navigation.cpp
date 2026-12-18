#include "play/imports.hpp"
#include "navigation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <queue>
#include <set>
#include <tuple>

namespace worldloom::apps::construction::navigation {
namespace {
using namespace core;
using sub_detail::DecF64;
using sub_detail::DecU64;
using sub_detail::ReadF64Json;
using sub_detail::ReadU64Json;
using Layer=KinematicSimulationLayer;
const Layer& Motion(const RuntimeWorld& world) {return dynamic_cast<const Layer&>(*View(world).kinematics.Get());}
const auto* ConstructionState(const RuntimeWorld& world) {return package::construction::Context(View(world).generic_shared);}

external::WorldStreamClientInput Control(const Stride& command) {
    external::WorldStreamClientInput input;
    input.move_x=command.x;
    input.move_y=command.y;
    input.move_z=command.z;
    input.buttons_mask=(command.jump ? kKinBtnJump : 0u)|(command.drop ? kKinBtnDropPlatform : 0u);
    return input;
}

Value Describe(const Stride& stride) {
    return Value(Value::Object{{"op",Value("stride")},{"x",DecF64(stride.x)},{"y",DecF64(stride.y)},
        {"z",DecF64(stride.z)},{"jump",Value(stride.jump)},{"drop",Value(stride.drop)},{"frames",DecU64(stride.frames)}});
}

double Distance(const KinematicActorState& state,const Destination& target) {
    return std::hypot(target.x-state.pos.x,target.y-state.pos.y,state.is_3d ? target.z-state.pos.z : 0.);
}

bool Safe(double x) {
    return std::isfinite(x) && x>static_cast<double>((std::numeric_limits<i32>::min)()+128) &&
        x<static_cast<double>((std::numeric_limits<i32>::max)()-128);
}

struct Area {
    i32 x{},y{},z{},size{},depth{};
    std::vector<driver::VoxelCellInfo> samples;

    driver::VoxelCellInfo Cell(i32 a,i32 b,i32 c) const {
        const i64 u=static_cast<i64>(a)-x,v=static_cast<i64>(b)-y,w=static_cast<i64>(c)-z;
        if (u<0 || v<0 || w<0 || u>=size || v>=size || w>=depth) {
            driver::VoxelCellInfo boundary{};
            boundary.solidity=driver::VoxelSolidity::SOLID;
            return boundary;
        }
        return samples[static_cast<std::size_t>((w*size+v)*size+u)];
    }
    bool Inside(const KinematicActorState& pose) const {
        const auto& p=pose.pos;
        const auto within=[](double value,i32 start,i32 length) {
            return value>=static_cast<double>(start)+1.0 && value<static_cast<double>(start+length)-1.0;
        };
        if (!within(p.x,x,size) || !within(p.y,y,size) || (pose.is_3d && !within(p.z,z,depth))) return false;
        const auto tile=Cell(static_cast<i32>(std::floor(p.x)),static_cast<i32>(std::floor(p.y)),
                             pose.is_3d ? static_cast<i32>(std::floor(p.z)) : 0);
        return tile.solidity!=driver::VoxelSolidity::HAZARD;
    }
};

struct State {
    KinematicActorState actor;
    std::size_t parent{};
    u64 depth{};
    Stride step;
    double distance{};
};

auto Key(const KinematicActorState& actor) {
    const auto& p=actor.pos;
    const auto& v=actor.vel;
    const auto quantize=[](double value) {return static_cast<i64>(std::llround(value*4));};
    return std::make_tuple(quantize(p.x),quantize(p.y),quantize(p.z),quantize(v.y),
        actor.on_ground,actor.air_jump_used,actor.in_fluid,actor.on_climbable);
}

std::vector<Stride> Options(const State& current,const Destination& target) {
    std::vector<Stride> moves;
    const auto& actor=current.actor;
    const double dx=target.x-actor.pos.x,dz=actor.is_3d ? target.z-actor.pos.z : 0;
    const double norm=std::hypot(dx,dz);
    const bool up=target.y-actor.pos.y>(actor.is_3d ? 0.25 : -0.25);
    const auto add=[&](double x,double z) {
        const auto scale=std::max(1.,std::hypot(x,z));
        Stride step;
        step.x=static_cast<f32>(x/scale);
        step.z=static_cast<f32>(z/scale);
        step.y=actor.on_climbable || actor.in_fluid ? (up ? 1.f : -1.f) : 0.f;
        if (norm<1.2 && norm>0 && actor.move_speed>0)
            step.frames=static_cast<unsigned>(std::clamp(std::round(norm*60./actor.move_speed),2.,12.));
        moves.push_back(step);
        if (actor.on_ground || actor.in_fluid || actor.coyote_timer>0 || (actor.has_double_jump && !actor.air_jump_used)) {
            step.jump=true;
            moves.push_back(step);
        }
    };
    if (norm>0.01) add(dx/norm,dz/norm);
    add(0,0);
    add(-1,0);
    add(1,0);
    if (actor.is_3d) {
        add(0,-1);add(0,1);
        add(-1,-1);add(-1,1);add(1,-1);add(1,1);
    }
    if (!up) {
        Stride drop;
        drop.drop=true;
        drop.y=-1;
        moves.push_back(drop);
    }
    return moves;
}

double GridDistance(const KinematicActorState& actor,const Coordinates& p);

Route SearchMap(const Area& area,const KinematicActorState& actor,const Destination& target,const Sight& targets,
                f32 gravity,const std::atomic_bool& cancelled) {
    const auto nearest=[&](const KinematicActorState& pose) {
        double distance=target.cell?(std::numeric_limits<double>::max)():Distance(pose,target);
        std::size_t index{};
        for (std::size_t i=0;i<targets.items.size();++i) {
            const auto d=GridDistance(pose,targets.items[i].position);
            if (d<distance) {index=i;distance=d;}
        }
        return std::make_pair(distance,index);
    };
    if (target.cell && targets.items.empty()) {
        Route result;
        result.description=Value(Value::Object{{"reason",Value("not_observed")},{"reachable",Value(false)},
            {"evaluated",DecU64(0)},{"states",DecU64(1)},{"matches",DecU64(0)},{"actions",Value(Value::Array{})}});
        return result;
    }
    const auto orient=[&](const KinematicActorState& pose) {
        Destination result;
        result.x=target.x;
        result.y=target.y;
        result.z=target.z;
        if (target.cell) {
            const auto& p=targets.items[nearest(pose).second].position;
            result.x=p.x+.5;
            result.y=p.y+.5;
            result.z=pose.is_3d?p.z+.5:0.;
        }
        return result;
    };

    const driver::VoxelSampler3D sample3=[&](i32 x,i32 y,i32 z){return area.Cell(x,y,z);};
    const driver::VoxelSampler2D sample2=[&](i32 x,i32 y){return area.Cell(x,y,0);};
    std::deque<State> states;
    states.push_back({actor,0,0,{},nearest(actor).first});
    using Candidate=std::pair<double,std::size_t>;
    std::priority_queue<Candidate,std::vector<Candidate>,std::greater<>> pending;
    pending.emplace(states[0].distance,0);
    std::set<decltype(Key(actor))> seen{Key(actor)};
    u64 attempts=0;
    std::size_t best{};
    bool depth_limited=false;
    while (!pending.empty() && attempts<target.evaluations && !cancelled.load()) {
        const auto index=pending.top().second;
        pending.pop();
        const auto& here=states[index];
        if (here.distance<=target.radius) {best=index;break;}
        if (here.depth>=target.depth) {depth_limited=true;continue;}
        for (const auto& step:Options(here,orient(here.actor))) {
            if (attempts>=target.evaluations || cancelled.load()) break;
            ++attempts;
            auto next=here.actor;
            Layer::ProjectControl(next,Control(step),step.frames,gravity,sample3,sample2);
            if (!area.Inside(next) || !seen.insert(Key(next)).second) continue;
            const auto distance=nearest(next).first;
            states.push_back({std::move(next),index,here.depth+1,step,distance});
            const auto added=states.size()-1;
            if (distance<states[best].distance) best=added;
            pending.emplace(distance+0.48*static_cast<double>(here.depth+1),added);
        }
    }
    Route result;
    const auto distance=states[best].distance;
    result.reached=distance<=target.radius;
    const auto* reason=result.reached ? (best ? "found":"already_met") :
        attempts>=target.evaluations ? "budget_limit" : depth_limited ? "depth_limit" : "no_route";
    Value::Array route;
    if (result.reached) {
        for (auto i=best;i;i=states[i].parent) {
            const auto& next=states[i];
            const auto& p=next.actor.pos;
            result.steps.push_back(next.step);
            route.emplace_back(Value::Object{{"title",Value(next.step.jump ? "跳跃" : next.step.drop ? "下落" : "移动")},
                {"action",Describe(next.step)},{"x",DecF64(p.x)},{"y",DecF64(p.y)},{"z",DecF64(p.z)}});
        }
        std::reverse(result.steps.begin(),result.steps.end());
        std::reverse(route.begin(),route.end());
    }
    result.description=Value(Value::Object{{"reachable",Value(result.reached)},{"reason",Value(reason)},
        {"distance",DecF64(distance)},{"evaluated",DecU64(attempts)},{"states",DecU64(states.size())},
        {"actions",Value(std::move(route))}});
    if (target.cell) {
        auto& fields=std::get<Value::Object>(result.description.data);
        fields.emplace_back("matches",DecU64(targets.items.size()));
        fields.emplace_back("truncated",Value(targets.truncated));
        if (result.reached) {
            result.selected=targets.items[nearest(states[best].actor).second];
            fields.emplace_back("cell",result.selected->description);
        }
    }
    return result;
}
} // namespace

bool ReadStride(const Value& input,bool volume,Stride& stride) {
    const auto component=[&](const char* key,f32& out) {
        if (!Member(input,key)) return true;
        double n{};
        if (!ReadF64Json(input,key,n) || n < -1 || n>1) return false;
        out=static_cast<f32>(n);
        return true;
    };
    u64 ticks=stride.frames;
    if (!component("x",stride.x) || !component("y",stride.y) || !component("z",stride.z) ||
        (!volume && stride.z!=0) || (Member(input,"jump") && !common_detail::ReadBool(input,"jump",stride.jump)) ||
        (Member(input,"drop") && !common_detail::ReadBool(input,"drop",stride.drop)) ||
        (Member(input,"frames") && !ReadU64Json(input,"frames",ticks)) || !ticks || ticks>40) return false;
    stride.frames=static_cast<unsigned>(ticks);
    return true;
}

bool ReadTarget(const Value& source,bool volume,CellQuery& target) {
    const auto* args=std::get_if<Value::Object>(&source.data);
    if (!args) return false;
    for (const auto& [key,_]:*args) {
        if (key!="key" && key!="kind" && key!="id" && key!="product" && key!="max_hardness" &&
            key!="solid" && key!="interactive" && key!="fluid" && key!="climbable" && key!="hazardous" &&
            key!="produces" && key!="usable" && key!="within" && key!="limit" && key!="at" && key!="radius") return false;
    }
    const auto flag=[&](const char* key,std::optional<bool>& value) {
        if (!Member(source,key)) return true;
        return common_detail::ReadBool(source,key,value.emplace());
    };
    const auto number=[&](const char* key,std::optional<u64>& value) {
        return !Member(source,key) || (ReadU64Json(source,key,value.emplace()) && *value<=65535);
    };
    const auto text=[&](const char* key,std::string& value) {
        return !Member(source,key) || (common_detail::ReadString(source,key,value) && !value.empty() && value.size()<=256);
    };
    if (const auto* point=Member(source,"at")) {
        const auto* values=std::get_if<Value::Object>(&point->data);
        const auto axis=[&](const char* key,i32& value) {
            i64 n{};
            if (!sub_detail::ReadI64Json(*point,key,n) || !Safe(static_cast<double>(n))) return false;
            value=static_cast<i32>(n);
            return true;
        };
        auto& at=target.at.emplace();
        if (!values || values->size()!=(volume?3u:2u) || !axis("x",at.x) || !axis("y",at.y) ||
            (volume && !axis("z",at.z))) return false;
    }
    if (Member(source,"radius")) {
        double radius{};
        if (!ReadF64Json(source,"radius",radius) || radius<=0 || radius>4) return false;
    }
    return text("key",target.key) && text("kind",target.kind) && number("id",target.id) &&
        number("product",target.product) && number("max_hardness",target.max_hardness) &&
        flag("solid",target.solid) && flag("interactive",target.interactive) && flag("climbable",target.climbable) &&
        flag("fluid",target.fluid) && flag("hazardous",target.hazardous) && flag("produces",target.produces) &&
        (!Member(source,"usable") || common_detail::ReadBool(source,"usable",target.usable)) &&
        (!Member(source,"within") || (ReadU64Json(source,"within",target.within) && target.within && target.within<=(volume?24u:48u))) &&
        (!Member(source,"limit") || (ReadU64Json(source,"limit",target.limit) && target.limit && target.limit<=128));
}

bool ReadDestination(const Value& goal,bool volume,Destination& dest) {
    const auto* args=std::get_if<Value::Object>(&goal.data);
    if (!args || std::any_of(args->begin(),args->end(),[](const auto& pair) {
            return pair.first!="position" && pair.first!="cell" && pair.first!="then" && pair.first!="until" && pair.first!="follow" &&
                pair.first!="max_depth" && pair.first!="max_evaluations";
        })) return false;
    const auto* position=Member(goal,"position");
    const auto* cell=Member(goal,"cell");
    const auto* follow=Member(goal,"follow");
    if (int(position!=nullptr)+int(cell!=nullptr)+int(follow!=nullptr)!=1) return false;
    if (follow) {
        const auto* options=std::get_if<Value::Object>(&follow->data);
        dest.follow=true;
        dest.radius=2.;
        if (!options || Member(goal,"then") || std::any_of(options->begin(),options->end(),[](const auto& entry) {
                return entry.first!="radius" && entry.first!="maintain";
            }) || (Member(*follow,"radius") && !ReadF64Json(*follow,"radius",dest.radius)) ||
            (Member(*follow,"maintain") && !common_detail::ReadBool(*follow,"maintain",dest.maintain))) return false;
    } else if (cell) {
        if (!ReadTarget(*cell,volume,dest.cell.emplace())) return false;
        dest.radius=2.25;
        if (Member(*cell,"radius") && !ReadF64Json(*cell,"radius",dest.radius)) return false;
    } else {
        const auto* coordinates=std::get_if<Value::Object>(&position->data);
        if (!coordinates || !ReadF64Json(*position,"x",dest.x) || !ReadF64Json(*position,"y",dest.y) ||
            (volume && !ReadF64Json(*position,"z",dest.z)) || (!volume && Member(*position,"z")) ||
            (Member(*position,"radius") && !ReadF64Json(*position,"radius",dest.radius))) return false;
    }
    if (const auto* until=Member(goal,"until")) dest.outcome=*until;
    if (const auto* command=Member(goal,"then")) {
        u64 id{};
        const auto* payload=Member(*command,"payload");
        const auto* op=Member(*command,"op");
        if (!op || *op!=Value("perform") || !payload || !std::holds_alternative<Value::Object>(payload->data) ||
            !ReadU64Json(*command,"rule_id",id) || !id ||
            (cell && (Member(*payload,"x") || Member(*payload,"y") || Member(*payload,"z")))) return false;
        dest.arrival=*command;
    }
    if ((Member(goal,"max_depth") && !ReadU64Json(goal,"max_depth",dest.depth)) ||
        (Member(goal,"max_evaluations") && !ReadU64Json(goal,"max_evaluations",dest.evaluations))) return false;
    return Safe(dest.x) && Safe(dest.y) && Safe(dest.z) && dest.radius>0 && dest.radius<=4 &&
        dest.depth && dest.depth<=32 && dest.evaluations && dest.evaluations<=32768;
}

namespace {
using Cell=package::construction::GenericCellDef;

const Cell* Foreground(const RuntimeWorld& world,const Coordinates& p) {
    const auto& grid=*ConstructionState(world)->grid;
    const auto& field=grid.Field();
    const auto& generator=grid.Generator();
    const bool volume=grid.Dimensions()==3;
    if ((!volume && (p.z || p.x<0 || p.x>=generator.Width())) || p.y<0 ||
        p.y>=(volume?grid.PartitionSize()[1]:generator.Height())) return nullptr;
    const auto [part,lx,ly,lz,index]=field.Locate(p.x,p.y,p.z);
    const auto* chunk=field.FindPartition(part);
    const auto cell=chunk?chunk->layers[0].Get(index):generator.SampleAt(p.x,p.y,p.z).fg_cell;
    const auto id=static_cast<std::uint16_t>(cell);
    if (!id) {
        static const Cell empty=[] {
            Cell result;
            result.name="空位";
            result.transparent=true;
            result.solid=false;
            result.hardness=0;
            return result;
        }();
        return &empty;
    }
    return grid.Catalog().FindCell(id);
}

bool Fits(const Cell& cell,const CellQuery& match,i64 power) {
    if (!cell.id && !(match.id && *match.id==0) && !match.at) return false;
    const auto is=[](const std::optional<bool>& expected,bool actual) {
        return !expected || actual==*expected;
    };
    return (!match.id || cell.id==*match.id) && (match.key.empty() || match.key==cell.key) &&
        (match.kind.empty() || match.kind==cell.block_entity_kind) &&
        (!match.product || cell.drop_item==*match.product) &&
        (!match.max_hardness || cell.hardness<=*match.max_hardness) &&
        (!match.usable || (cell.hardness<255 && cell.hardness<=power && !cell.hazardous)) &&
        is(match.produces,cell.drop_item!=0) && is(match.solid,cell.solid) && is(match.interactive,cell.interactive) &&
        is(match.climbable,cell.climbable) && is(match.fluid,cell.liquid) && is(match.hazardous,cell.hazardous);
}

double GridDistance(const KinematicActorState& actor,const Coordinates& p) {
    return std::hypot(p.x+.5-actor.pos.x,p.y+.5-actor.pos.y,actor.is_3d?p.z+.5-actor.pos.z:0.);
}

bool Visible(const RuntimeWorld& world,const KinematicActorState& actor,const Coordinates& target) {
    const std::array<double,3> origin{actor.pos.x,actor.pos.y,actor.is_3d?static_cast<double>(actor.pos.z):0.5};
    const std::array<i32,3> end{target.x,target.y,target.z};
    std::array<i32,3> current{},direction{};
    std::array<double,3> frontier{},increment{};
    for (std::size_t axis=0;axis<3;++axis) {
        current[axis]=static_cast<i32>(std::floor(origin[axis]));
        const auto difference=static_cast<double>(end[axis])+.5-origin[axis];
        direction[axis]=difference<0?-1:1;
        if (current[axis]==end[axis]) {
            frontier[axis]=2;
            continue;
        }
        increment[axis]=1./std::abs(difference);
        const auto face=current[axis]+(difference>0?1:0);
        frontier[axis]=std::abs(face-origin[axis])*increment[axis];
    }
    while (current!=end) {
        const auto cursor=*std::min_element(frontier.begin(),frontier.end());
        if (cursor>1.) return false;
        for (std::size_t axis=0;axis<3;++axis) if (frontier[axis]<=cursor) {
            current[axis]+=direction[axis];
            frontier[axis]+=increment[axis];
        }
        if (current==end) break;
        const auto* cell=Foreground(world,{current[0],current[1],current[2]});
        if (!cell || (cell->solid && !cell->transparent)) return false;
    }
    return true;
}

Landmark Mark(const RuntimeWorld& world,const Coordinates& position,const Cell& cell,double distance,i64 power) {
    Value::Object record{{"id",DecU64(cell.id)},{"key",Value(cell.key)},{"name",Value(cell.name)},
        {"x",sub_detail::DecI64(position.x)},{"y",sub_detail::DecI64(position.y)},
        {"distance",DecF64(distance)},{"kind",Value(cell.block_entity_kind)},{"hardness",DecU64(cell.hardness)},
        {"usable",Value(cell.hardness<255 && cell.hardness<=power && !cell.hazardous)},
        {"solid",Value(cell.solid)},{"interactive",Value(cell.interactive)},{"climbable",Value(cell.climbable)},
        {"hazardous",Value(cell.hazardous)},{"fluid",Value(cell.liquid)},{"produces",Value(cell.drop_item!=0)}};
    if (View(world).projection->Dimensions()==3) record.emplace_back("z",sub_detail::DecI64(position.z));
    if (cell.drop_item) {
        record.emplace_back("product",DecU64(cell.drop_item));
        if (const auto* drop=ConstructionState(world)->catalog->FindItem(cell.drop_item))
            record.emplace_back("product_name",Value(drop->name));
    }
    return {position,cell.id,distance,Value(std::move(record))};
}
} // namespace

bool InSight(const RuntimeWorld& world,const KinematicActorState& actor,const CellQuery& query,
             i64 power,const Landmark& cell) {
    if (!Safe(actor.pos.x) || !Safe(actor.pos.y) || !Safe(actor.pos.z) ||
        GridDistance(actor,cell.position)>static_cast<double>(query.within)) return false;
    const auto* now=Foreground(world,cell.position);
    return now && now->id==cell.id && Fits(*now,query,power) && Visible(world,actor,cell.position);
}

Sight Discover(const RuntimeWorld& world,const KinematicActorState& actor,const CellQuery& query,
               i64 power,const std::atomic_bool* stopped) {
    Sight result;
    if (!actor.alive || !Safe(actor.pos.x) || !Safe(actor.pos.y) || !Safe(actor.pos.z) ||
        !ConstructionState(world) || !ConstructionState(world)->grid || !ConstructionState(world)->catalog) return result;
    const auto radius=static_cast<i32>(query.within);
    const auto depth=actor.is_3d?radius:0;
    const Coordinates start{static_cast<i32>(std::floor(actor.pos.x)),static_cast<i32>(std::floor(actor.pos.y)),
        actor.is_3d?static_cast<i32>(std::floor(actor.pos.z)):0};
    struct Candidate {double distance;Coordinates position;const Cell* cell;};
    std::vector<Candidate> candidates;
    const auto consider=[&](Coordinates p) {
        const auto distance=GridDistance(actor,p);
        if (distance>static_cast<double>(radius)) return;
        const auto* cell=Foreground(world,p);
        if (!cell || !Fits(*cell,query,power)) return;
        candidates.push_back({distance,p,cell});
    };
    if (query.at) consider(*query.at);
    else for (auto z=start.z-depth;z<=start.z+depth;++z) for (auto y=start.y-radius;y<=start.y+radius;++y) {
        if (stopped && stopped->load()) return {};
        for (auto x=start.x-radius;x<=start.x+radius;++x) consider({x,y,z});
    }
    std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){
        return std::tie(a.distance,a.position.x,a.position.y,a.position.z)<
            std::tie(b.distance,b.position.x,b.position.y,b.position.z);
    });
    for (const auto& row:candidates) {
        if (stopped && stopped->load()) return {};
        if (!Visible(world,actor,row.position)) continue;
        if (result.items.size()>=query.limit) {result.truncated=true;break;}
        result.items.push_back(Mark(world,row.position,*row.cell,row.distance,power));
    }
    return result;
}

std::optional<KinematicActorState> Pose(const RuntimeWorld& world,u64 actor) {
    if (!View(world).projection || !ConstructionState(world) || !View(world).ActiveRuntime()) return std::nullopt;
    if (const auto* current=Motion(world).FindActor(actor)) {
        auto state=*current;
        state.pending_inputs.clear();
        return state;
    }
    auto movement=std::make_unique<Layer>();
    const auto snapshot=View(world).ActiveRuntime()->FilteredSnapshot(View(world).SnapshotFilter());
    movement->AttachOrSyncActor(actor,1,View(world).projection->Dimensions()==3,snapshot,0);
    movement->SyncActorsFromSnapshot(snapshot,ConstructionState(world)->catalog.get());
    const auto* pose=movement->FindActor(actor);
    return pose ? std::optional<KinematicActorState>{*pose} : std::nullopt;
}

void Advance(KinematicActorState& state,const RuntimeWorld& world,const Stride& command) {
    const driver::VoxelSampler3D volume=[&](i32 x,i32 y,i32 z){return Layer::CellInfo(View(world).projection->QueryCell(x,y,z));};
    const driver::VoxelSampler2D plane=[&](i32 x,i32 y){return volume(x,y,0);};
    Layer::ProjectControl(state,Control(command),command.frames,Motion(world).Gravity(),volume,plane);
}

Search Plan(const RuntimeWorld& world,const KinematicActorState& actor,const Destination& destination,Sight targets) {
    if (!View(world).projection || !actor.alive || !Safe(actor.pos.x) || !Safe(actor.pos.y) || !Safe(actor.pos.z)) return {};
    auto area=std::make_shared<Area>();
    const auto distance=destination.cell?static_cast<double>(destination.cell->within):Distance(actor,destination);
    const auto radius=static_cast<i32>(std::clamp(std::ceil(distance)+6.,9.,actor.is_3d?24.:48.));
    area->x=static_cast<i32>(std::floor(actor.pos.x))-radius;
    area->y=static_cast<i32>(std::floor(actor.pos.y))-radius;
    area->z=actor.is_3d ? static_cast<i32>(std::floor(actor.pos.z))-radius : 0;
    area->size=radius*2+1;
    area->depth=actor.is_3d ? area->size : 1;
    area->samples.reserve(static_cast<std::size_t>(area->size*area->size*area->depth));
    for (i32 z=0;z<area->depth;++z) for (i32 y=0;y<area->size;++y) for (i32 x=0;x<area->size;++x)
        area->samples.push_back(Layer::CellInfo(View(world).projection->QueryCell(area->x+x,area->y+y,area->z+z)));
    return [area,actor,destination,targets=std::move(targets),gravity=Motion(world).Gravity()](const std::atomic_bool& cancelled){
        return SearchMap(*area,actor,destination,targets,gravity,cancelled);
    };
}

} // namespace worldloom::apps::construction::navigation
