#pragma once
#include <worldloom/sdk/v1/play.hpp>

#include "motion.hpp"

namespace worldloom::apps::construction::navigation {

struct Stride {
    core::f32 x{},y{},z{};
    unsigned frames{12};
    bool jump{},drop{};
};

struct Coordinates {
    core::i32 x{},y{},z{};
};

struct CellQuery {
    std::optional<core::u64> id,product,max_hardness;
    std::optional<bool> solid,interactive,climbable,fluid,hazardous,produces;
    std::optional<Coordinates> at;
    std::string key,kind;
    bool usable{};
    core::u64 within{12},limit{64};
};

struct Landmark {
    Coordinates position;
    core::u64 id{};
    double distance{};
    core::Value description;
};

struct Sight {
    std::vector<Landmark> items;
    bool truncated{};
};

struct Destination {
    double x{},y{},z{},radius{0.8};
    core::u64 depth{16},evaluations{2048};
    std::optional<CellQuery> cell;
    std::optional<core::Value> arrival;
    std::optional<core::Value> outcome;
    bool follow{},maintain{};
};

struct Route {
    std::vector<Stride> steps;
    core::Value description;
    bool reached{};
    std::optional<Landmark> selected;
};

[[nodiscard]] bool ReadTarget(const core::Value& source,bool volume,CellQuery& target);
[[nodiscard]] Sight Discover(const RuntimeWorld& world,const KinematicActorState& actor,
                             const CellQuery& query,core::i64 power,const std::atomic_bool* stopped);
[[nodiscard]] bool InSight(const RuntimeWorld& world,const KinematicActorState& actor,
                           const CellQuery& query,core::i64 power,const Landmark& cell);

[[nodiscard]] bool ReadStride(const core::Value& input,bool volume,Stride& stride);
[[nodiscard]] bool ReadDestination(const core::Value& goal,bool volume,Destination& dest);
[[nodiscard]] std::optional<KinematicActorState> Pose(const RuntimeWorld& world,core::u64 actor);
void Advance(KinematicActorState& state,const RuntimeWorld& world,const Stride& command);
using Search=std::function<Route(const std::atomic_bool&)>;
[[nodiscard]] Search Plan(const RuntimeWorld& world,const KinematicActorState& actor,const Destination& destination,Sight targets={});

} // namespace worldloom::apps::construction::navigation
