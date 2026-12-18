#pragma once
#include <worldloom/driver/service_router.hpp>

namespace worldloom::package::construction {
using namespace driver;
struct DynamicsBindings {
    u32 pos_x_field{30};
    u32 pos_y_field{31};
    u32 pos_z_field{32};
    u32 vel_x_field{33};
    u32 vel_y_field{34};
    u32 vel_z_field{35};
    u32 class_tag_field{1};
    u32 alive_field{2};
    u32 world_tick_field{15};
    u32 day_time_field{16};
    u32 weather_field{17};
    u32 day_speed_field{19};
    u32 fire_spread_field{20};
    u32 active_fires_field{25};
    u32 hp_field{50};
    u32 contact_damage_field{111};
    u32 owner_entity_field{114};
    u32 proj_gravity_field{116};
    u64 world_authority_entity{10};
    u32 fire_cell_id{0};
    bool is_3d{true};
    f32 gravity{9.81f};
    std::function<bool(i32, i32, i32)> is_solid_cell{};
    std::function<u32(i32, i32, i32, u8)> sample_layer_cell{};
    std::vector<std::string> enabled_capabilities{};
};

[[nodiscard]] ErrorCode RegisterDynamics(
    WorldCapabilityRouter& router,
    const DynamicsBindings& bindings,
    u32 default_priority = 100
);

} // namespace worldloom::package::construction
