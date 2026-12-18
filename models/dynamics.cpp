#include "dynamics.hpp"
#include <worldloom/driver/boids_flocking.hpp>
#include <worldloom/driver/cellular_wildfire.hpp>
#include <worldloom/driver/hydrology_swe.hpp>
#include <worldloom/driver/minkowski_ccd.hpp>
#include <worldloom/driver/navmesh_pathfinder.hpp>
#include <worldloom/driver/patch_compaction.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace worldloom::package::construction {

namespace {

[[nodiscard]] double ReadRealField(
    const kernel::WorldSnapshot* snap,
    kernel::PersistentIdentity entity,
    u32 field_id,
    double fallback = 0.0
) noexcept {
    if (!snap) return fallback;
    const auto v = snap->ReadField(entity, field_id);
    if (!v.has_value()) return fallback;
    if (const auto* d = std::get_if<f64>(&v->StorageValue())) return *d;
    if (const auto* i = std::get_if<i64>(&v->StorageValue())) return static_cast<double>(*i);
    if (const auto* u = std::get_if<u64>(&v->StorageValue())) return static_cast<double>(*u);
    return fallback;
}

[[nodiscard]] bool ReadBoolField(
    const kernel::WorldSnapshot* snap,
    kernel::PersistentIdentity entity,
    u32 field_id,
    bool fallback = false
) noexcept {
    if (!snap) return fallback;
    const auto v = snap->ReadField(entity, field_id);
    if (!v.has_value()) return fallback;
    if (const auto* b = std::get_if<bool>(&v->StorageValue())) return *b;
    return fallback;
}

[[nodiscard]] std::string ReadTextField(
    const kernel::WorldSnapshot* snap,
    kernel::PersistentIdentity entity,
    u32 field_id
) {
    if (!snap) return {};
    const auto v = snap->ReadField(entity, field_id);
    if (!v.has_value()) return {};
    if (const auto* s = std::get_if<std::string>(&v->StorageValue())) return *s;
    return {};
}

class BuiltinGjkCcdDriver final : public IWorldDriver {
public:
    explicit BuiltinGjkCcdDriver(DynamicsBindings b) : b_(b) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        return ErrorCode::SUCCESS;
    }

    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0) return ErrorCode::SUCCESS;
        try {
            const f32 dt = static_cast<f32>(ctx.delta_time);
            struct Body {
                kernel::PersistentIdentity id{};
                float3 pos{};
                float3 vel{};
                ColliderShape shape{};
                double hp{100.0};
                double dmg{0.0};
                u64 owner{0};
                bool is_projectile{false};
            };
            std::vector<Body> projectiles;
            std::vector<Body> targets;
            for (const auto& [pid, est] : ctx.snapshot->entities) {
                (void)est;
                if (!ReadBoolField(ctx.snapshot, pid, b_.alive_field, true)) continue;
                const std::string tag = ReadTextField(ctx.snapshot, pid, b_.class_tag_field);
                Body body;
                body.id = pid;
                body.pos = {
                    static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_x_field)),
                    static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_y_field)),
                    static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_z_field)),
                };
                body.vel = {
                    static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.vel_x_field)),
                    static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.vel_y_field)),
                    static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.vel_z_field)),
                };
                body.hp = ReadRealField(ctx.snapshot, pid, b_.hp_field, 0.0);
                body.dmg = ReadRealField(ctx.snapshot, pid, b_.contact_damage_field, 0.0);
                if (tag == "projectile") {
                    if (const auto owner = ctx.snapshot->ReadField(pid, b_.owner_entity_field)) {
                        const auto& value = owner->StorageValue();
                        if (const auto* id = std::get_if<u64>(&value)) body.owner = *id;
                        else if (const auto* signed_id = std::get_if<i64>(&value); signed_id && *signed_id > 0)
                            body.owner = static_cast<u64>(*signed_id);
                        else if (const auto* real = std::get_if<f64>(&value); real && *real > 0 && *real < 0x1p64)
                            body.owner = static_cast<u64>(*real);
                    }
                    body.is_projectile = true;
                    body.shape.shape_type = ColliderShapeType::SHAPE_SPHERE;
                    body.shape.radius = 0.25f;
                    projectiles.push_back(body);
                } else if (body.hp > 0.0) {
                    body.shape.shape_type = ColliderShapeType::SHAPE_AABB;
                    body.shape.half_extents = {0.45f, 0.9f, b_.is_3d ? 0.45f : 0.5f};
                    targets.push_back(body);
                }
            }

            // Exclude peers before choosing a contact so an ignored body neither
            // receives an impulse nor consumes the moving entity.
            const auto* peer_class = ctx.GetExtension<std::string_view>("physics.ccd.non_colliding_class");
            for (const auto& proj : projectiles) {
                const bool exclude_peers = peer_class && !peer_class->empty() && proj.owner &&
                    ReadTextField(ctx.snapshot, {proj.owner}, b_.class_tag_field) == *peer_class;
                for (auto& tgt : targets) {
                    if (tgt.hp <= 0.0) continue;
                    if (proj.owner != 0 && proj.owner == tgt.id.value) continue;
                    if (exclude_peers && ReadTextField(ctx.snapshot, tgt.id, b_.class_tag_field) == *peer_class) continue;
                    const GJKResult res = GJKPhysicsSolver::SolveSweptCCD(
                        proj.shape, proj.pos, proj.vel, tgt.shape, tgt.pos, tgt.vel, dt, 12u);
                    if (res.intersecting) {
                        ContactManifold manifold{};
                        manifold.entity_a = proj.id;
                        manifold.entity_b = tgt.id;
                        manifold.normal = res.normal;
                        manifold.contact_point = res.contact_point;
                        manifold.toi = res.toi;
                        manifold.is_touching = true;
                        const f32 impulse = GJKPhysicsSolver::ComputeCollisionImpulse(
                            manifold, 1.0f, 0.5f, proj.vel, tgt.vel, 0.1f);
                        const double next_hp = (std::max)(0.0, tgt.hp - proj.dmg);
                        tgt.hp = next_hp;
                        WorldFieldPatch hit{tgt.id, b_.hp_field, WorldPatchOp::SET, kernel::PropertyValue(next_hp)};
                        hit.source_entity = kernel::PersistentIdentity{proj.owner};
                        if (!out_patches.Push(hit)) return ErrorCode::ERR_PATCH_INVALID_DATA_TYPE;
                        static_cast<void>(out_patches.Push({tgt.id, b_.vel_x_field, WorldPatchOp::ADD,
                            kernel::PropertyValue(static_cast<double>(res.normal.x * impulse * 0.25f))}));
                        static_cast<void>(out_patches.Push({proj.id, b_.alive_field, WorldPatchOp::SET, kernel::PropertyValue(false)}));
                        break;
                    }
                }
            }
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }

    ErrorCode Shutdown() noexcept override { return ErrorCode::SUCCESS; }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kPhysicsCcd; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_gjk_ccd"; }

private:
    DynamicsBindings b_;
    u32 priority_{100};
};

class BuiltinCellularFireDriver final : public IWorldDriver {
public:
    explicit BuiltinCellularFireDriver(DynamicsBindings b) : b_(b), solver_(16, 20.0f) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        solver_.Clear();
        return ErrorCode::SUCCESS;
    }

    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0) return ErrorCode::SUCCESS;
        try {
            const kernel::PersistentIdentity world_pid{b_.world_authority_entity};
            const std::string weather = ReadTextField(ctx.snapshot, world_pid, b_.weather_field);
            const bool spread_enabled = ReadBoolField(ctx.snapshot, world_pid, b_.fire_spread_field, true);
            const f32 rain = (weather == "rain" || weather == "storm") ? 0.85f : 0.0f;
            solver_.SetWeather(2, 0, rain, 20.0f);

            // Seed cellular fire solver from real spatial field around active actors/world origin when sampler is wired
            u64 active_fires = 0;
            if (b_.sample_layer_cell && b_.fire_cell_id != 0) {
                for (const auto& [pid, _] : ctx.snapshot->entities) {
                    if (!ReadBoolField(ctx.snapshot, pid, b_.alive_field, true)) continue;
                    const std::string tag = ReadTextField(ctx.snapshot, pid, b_.class_tag_field);
                    if (tag != "player" && pid.value != b_.world_authority_entity) continue;
                    const i32 cx = static_cast<i32>(std::floor(ReadRealField(ctx.snapshot, pid, b_.pos_x_field, 16.0)));
                    const i32 cy = static_cast<i32>(std::floor(ReadRealField(ctx.snapshot, pid, b_.pos_y_field, 40.0)));
                    const i32 cz = b_.is_3d ? static_cast<i32>(std::floor(ReadRealField(ctx.snapshot, pid, b_.pos_z_field, 16.0))) : 0;
                    const i32 rad = 12;
                    for (i32 dx = -rad; dx <= rad; ++dx) {
                        for (i32 dz = (b_.is_3d ? -rad : 0); dz <= (b_.is_3d ? rad : 0); ++dz) {
                            const i32 sy = b_.is_3d ? cy : (cy + dz);
                            if (b_.sample_layer_cell(cx + dx, sy, cz + dz, 0) == b_.fire_cell_id) {
                                ++active_fires;
                                if (spread_enabled) {
                                    (void)solver_.Ignite(cx + dx, b_.is_3d ? (cz + dz) : sy, 280.0f, 1.0f, 10u);
                                }
                            }
                        }
                    }
                    break;
                }
            }
            if (solver_.ActiveChunkCount() > 0) {
                static_cast<void>(solver_.Step(static_cast<f32>((std::min)(ctx.delta_time, 0.5))));
            }
            if (ctx.snapshot->entities.contains(world_pid)) {
                static_cast<void>(out_patches.Push({
                    world_pid, b_.active_fires_field, WorldPatchOp::SET,
                    kernel::PropertyValue(static_cast<i64>(active_fires))}));
            }
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }

    ErrorCode Shutdown() noexcept override {
        solver_.Clear();
        return ErrorCode::SUCCESS;
    }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kCellularFire; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_cellular_fire"; }

    ChunkedCellularFireSolver& Solver() noexcept { return solver_; }

private:
    DynamicsBindings b_;
    ChunkedCellularFireSolver solver_;
    u32 priority_{100};
};

class BuiltinHydrologySweDriver final : public IWorldDriver {
public:
    explicit BuiltinHydrologySweDriver(DynamicsBindings b) : b_(b), solver_(16) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        solver_.Clear();
        return ErrorCode::SUCCESS;
    }

    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0) return ErrorCode::SUCCESS;
        try {
            if (b_.sample_layer_cell && solver_.ActiveChunkCount() == 0) {
                const i32 base_x = 16, base_z = 16, base_y = 40;
                for (i32 dx = -6; dx <= 6; ++dx) {
                    for (i32 dz = -6; dz <= 6; ++dz) {
                        const u32 fl = b_.sample_layer_cell(base_x + dx, base_y, b_.is_3d ? (base_z + dz) : 0, 2);
                        const u8 lvl = static_cast<u8>(fl & 0xFFu);
                        if (lvl > 0) {
                            HydrologyCellPOD hc{};
                            hc.water_height_packed = PackWaterHeight(static_cast<f32>(lvl) / 255.0f);
                            (void)solver_.SetCell(base_x + dx, base_z + dz, hc);
                        }
                    }
                }
            }
            if (solver_.ActiveChunkCount() > 0) {
                static_cast<void>(solver_.Step(static_cast<f32>((std::min)(ctx.delta_time, 0.25))));
            }
            if (b_.sample_layer_cell) {
                for (const auto& [pid, _] : ctx.snapshot->entities) {
                    if (!ReadBoolField(ctx.snapshot, pid, b_.alive_field, true)) continue;
                    const std::string tag = ReadTextField(ctx.snapshot, pid, b_.class_tag_field);
                    if (tag != "mob" && tag != "fauna" && tag != "dropped_item") continue;
                    const i32 gx = static_cast<i32>(std::floor(ReadRealField(ctx.snapshot, pid, b_.pos_x_field)));
                    const i32 gy = static_cast<i32>(std::floor(ReadRealField(ctx.snapshot, pid, b_.pos_y_field)));
                    const i32 gz = b_.is_3d ? static_cast<i32>(std::floor(ReadRealField(ctx.snapshot, pid, b_.pos_z_field))) : 0;
                    const u32 fl = b_.sample_layer_cell(gx, gy, gz, 2);
                    if (((fl >> 8) & 0xFFu) == 1u && (fl & 0xFFu) > 0u) {
                        const double vy = ReadRealField(ctx.snapshot, pid, b_.vel_y_field, 0.0);
                        const double buoyant = b_.is_3d ? 0.35 : -0.35;
                        static_cast<void>(out_patches.Push({
                            pid, b_.vel_y_field, WorldPatchOp::SET, kernel::PropertyValue(vy * 0.75 + buoyant)}));
                    }
                }
            }
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }

    ErrorCode Shutdown() noexcept override {
        solver_.Clear();
        return ErrorCode::SUCCESS;
    }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kHydrologyFlow; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_hydrology_swe"; }

private:
    DynamicsBindings b_;
    ChunkedHydrologySolver solver_;
    u32 priority_{100};
};

class BuiltinVoxelFluidDriver final : public IWorldDriver {
public:
    explicit BuiltinVoxelFluidDriver(DynamicsBindings b) : b_(b) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        return ErrorCode::SUCCESS;
    }
    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0 || !b_.sample_layer_cell) return ErrorCode::SUCCESS;
        try {
            for (const auto& [pid, _] : ctx.snapshot->entities) {
                if (!ReadBoolField(ctx.snapshot, pid, b_.alive_field, true)) continue;
                const std::string tag = ReadTextField(ctx.snapshot, pid, b_.class_tag_field);
                if (tag != "dropped_item" && tag != "mob" && tag != "fauna") continue;
                const double px = ReadRealField(ctx.snapshot, pid, b_.pos_x_field);
                const double py = ReadRealField(ctx.snapshot, pid, b_.pos_y_field);
                const double pz = b_.is_3d ? ReadRealField(ctx.snapshot, pid, b_.pos_z_field) : 0.0;
                const i32 gx = static_cast<i32>(std::floor(px));
                const i32 gy = static_cast<i32>(std::floor(py));
                const i32 gz = static_cast<i32>(std::floor(pz));
                const u32 f0 = b_.sample_layer_cell(gx, gy, gz, 2);
                const u8 lvl0 = static_cast<u8>(f0 & 0xFFu);
                if (((f0 >> 8) & 0xFFu) == 0u || lvl0 == 0u) continue;
                const u8 lvl_px = static_cast<u8>(b_.sample_layer_cell(gx + 1, gy, gz, 2) & 0xFFu);
                const u8 lvl_nx = static_cast<u8>(b_.sample_layer_cell(gx - 1, gy, gz, 2) & 0xFFu);
                const double drift_x = (lvl_px < lvl0 ? 0.12 : 0.0) - (lvl_nx < lvl0 ? 0.12 : 0.0);
                if (std::abs(drift_x) > 1e-4 && (!b_.is_solid_cell || !b_.is_solid_cell(static_cast<i32>(std::floor(px + drift_x)), gy, gz))) {
                    static_cast<void>(out_patches.Push({pid, b_.pos_x_field, WorldPatchOp::SET, kernel::PropertyValue(px + drift_x)}));
                }
            }
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }
    ErrorCode Shutdown() noexcept override { return ErrorCode::SUCCESS; }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kVoxelFluid; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_voxel_fluid"; }

private:
    DynamicsBindings b_;
    u32 priority_{100};
};

class BuiltinNavMeshDriver final : public IWorldDriver {
public:
    explicit BuiltinNavMeshDriver(DynamicsBindings b) : b_(b) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        graph_.Clear();
        return ErrorCode::SUCCESS;
    }
    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0) return ErrorCode::SUCCESS;
        try {
            graph_.Clear();
            for (const auto& [pid, _] : ctx.snapshot->entities) {
                if (!ReadBoolField(ctx.snapshot, pid, b_.alive_field, true)) continue;
                if (ReadTextField(ctx.snapshot, pid, b_.class_tag_field) != "npc") continue;
                const f32 nx = static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_x_field));
                const f32 ny = static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_y_field));
                const f32 nz = b_.is_3d ? static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_z_field)) : 0.0f;
                const i32 gx = static_cast<i32>(std::floor(nx));
                const i32 gy = static_cast<i32>(std::floor(ny));
                const i32 gz = static_cast<i32>(std::floor(nz));

                for (i32 dx = -4; dx <= 4; ++dx) {
                    const i32 cx = gx + dx;
                    const bool head_free = !b_.is_solid_cell || !b_.is_solid_cell(cx, gy, gz);
                    const bool foot_solid = !b_.is_solid_cell || b_.is_solid_cell(cx, b_.is_3d ? (gy - 1) : (gy + 1), gz);
                    if (head_free && foot_solid) {
                        const f32 x0 = static_cast<f32>(cx);
                        const f32 z0 = static_cast<f32>(gz) - 0.5f;
                        const u32 v0 = graph_.AddVertex({x0, z0});
                        const u32 v1 = graph_.AddVertex({x0 + 1.0f, z0});
                        const u32 v2 = graph_.AddVertex({x0 + 1.0f, z0 + 1.0f});
                        const u32 v3 = graph_.AddVertex({x0, z0 + 1.0f});
                        NavMeshPolygon poly;
                        poly.vertex_indices = {v0, v1, v2, v3};
                        static_cast<void>(graph_.AddPolygon(std::move(poly)));
                    }
                }
                const f32 patrol_dir = ((ctx.execution_tick / 40u) % 2u == 0u) ? 1.0f : -1.0f;
                const auto path = graph_.FindPath({nx, nz}, {nx + patrol_dir * 2.0f, nz});
                if (path.is_valid && path.waypoints.size() >= 2) {
                    const double target_x = static_cast<double>(nx) +
                        std::clamp(static_cast<double>(path.waypoints[1].x - nx), -0.25, 0.25);
                    const i32 tx = static_cast<i32>(std::floor(target_x));
                    if (!b_.is_solid_cell || !b_.is_solid_cell(tx, gy, gz)) {
                        static_cast<void>(out_patches.Push({
                            pid, b_.pos_x_field, WorldPatchOp::SET, kernel::PropertyValue(target_x)}));
                    }
                }
            }
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }
    ErrorCode Shutdown() noexcept override {
        graph_.Clear();
        return ErrorCode::SUCCESS;
    }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kDynamicNavmesh; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_navmesh"; }

private:
    DynamicsBindings b_;
    NavMeshGraph graph_;
    u32 priority_{100};
};

class BuiltinBoidsDriver final : public IWorldDriver {
public:
    explicit BuiltinBoidsDriver(DynamicsBindings b) : b_(b) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        solver_.Clear();
        BoidsFlockingConfig cfg{};
        cfg.max_speed = 4.5f;
        cfg.neighbor_radius = 6.0f;
        cfg.separation_radius = 1.6f;
        static_cast<void>(solver_.SetConfig(cfg));
        return ErrorCode::SUCCESS;
    }

    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0) return ErrorCode::SUCCESS;
        try {
            solver_.Clear();
            float3 attractor{0.0f, 0.0f, 0.0f};
            u32 attractor_count = 0;
            for (const auto& [pid, est] : ctx.snapshot->entities) {
                (void)est;
                if (!ReadBoolField(ctx.snapshot, pid, b_.alive_field, true)) continue;
                const std::string tag = ReadTextField(ctx.snapshot, pid, b_.class_tag_field);
                if (tag == "fauna") {
                    BoidAgent ag{};
                    ag.entity = pid;
                    ag.pos = {
                        static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_x_field)),
                        static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_y_field)),
                        static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_z_field)),
                    };
                    ag.vel = {
                        static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.vel_x_field)),
                        static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.vel_y_field)),
                        static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.vel_z_field)),
                    };
                    ag.flock_id = 1;
                    static_cast<void>(solver_.AddBoid(ag));
                } else if (tag == "actor" || tag == "player") {
                    attractor.x += static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_x_field));
                    attractor.y += static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_y_field));
                    attractor.z += static_cast<f32>(ReadRealField(ctx.snapshot, pid, b_.pos_z_field));
                    ++attractor_count;
                }
            }
            if (solver_.Size() == 0) return ErrorCode::SUCCESS;
            if (attractor_count > 0) {
                const f32 inv = 1.0f / static_cast<f32>(attractor_count);
                attractor = {attractor.x * inv, attractor.y * inv, attractor.z * inv};
            }
            BoidsFieldMapping mapping{};
            mapping.pos_x_field = b_.pos_x_field;
            mapping.pos_y_field = b_.pos_y_field;
            mapping.pos_z_field = b_.pos_z_field;
            mapping.vel_x_field = b_.vel_x_field;
            mapping.vel_y_field = b_.vel_y_field;
            mapping.vel_z_field = b_.vel_z_field;
            WorldPatchBatch raw_boids;
            static_cast<void>(solver_.StepSimulation(
                static_cast<f32>((std::min)(ctx.delta_time, 0.25)), attractor, &raw_boids, mapping));
            if (b_.is_solid_cell) {
                std::map<u64, float3> next_pos;
                for (const auto& p : raw_boids.Patches()) {
                    auto& np = next_pos[p.entity.value];
                    if (np.x == 0.0f && np.y == 0.0f && np.z == 0.0f) {
                        np.x = static_cast<f32>(ReadRealField(ctx.snapshot, p.entity, b_.pos_x_field));
                        np.y = static_cast<f32>(ReadRealField(ctx.snapshot, p.entity, b_.pos_y_field));
                        np.z = b_.is_3d ? static_cast<f32>(ReadRealField(ctx.snapshot, p.entity, b_.pos_z_field)) : 0.0f;
                    }
                    if (const auto* dv = std::get_if<f64>(&p.value.StorageValue())) {
                        if (p.field_id == b_.pos_x_field) np.x = static_cast<f32>(*dv);
                        else if (p.field_id == b_.pos_y_field) np.y = static_cast<f32>(*dv);
                        else if (p.field_id == b_.pos_z_field) np.z = static_cast<f32>(*dv);
                    }
                }
                for (auto& [eid_val, np] : next_pos) {
                    const i32 gx = static_cast<i32>(std::floor(np.x));
                    i32 gy = static_cast<i32>(std::floor(np.y));
                    const i32 gz = b_.is_3d ? static_cast<i32>(std::floor(np.z)) : 0;
                    if (b_.is_3d) {
                        int lifts = 0;
                        while (b_.is_solid_cell(gx, gy, gz) && lifts < 16) { ++gy; np.y = static_cast<f32>(gy) + 0.5f; ++lifts; }
                        int drops = 0;
                        while (gy > 2 && !b_.is_solid_cell(gx, gy - 1, gz) && drops < 4) { --gy; np.y = static_cast<f32>(gy) + 0.5f; ++drops; }
                    } else {
                        np.z = 0.0f;
                        int lifts = 0;
                        while (gy > 2 && b_.is_solid_cell(gx, gy, 0) && lifts < 16) { --gy; np.y = static_cast<f32>(gy) - 0.5f; ++lifts; }
                    }
                    const kernel::PersistentIdentity epid{eid_val};
                    static_cast<void>(out_patches.Push({epid, b_.pos_x_field, WorldPatchOp::SET, kernel::PropertyValue(static_cast<f64>(np.x))}));
                    static_cast<void>(out_patches.Push({epid, b_.pos_y_field, WorldPatchOp::SET, kernel::PropertyValue(static_cast<f64>(np.y))}));
                    static_cast<void>(out_patches.Push({epid, b_.pos_z_field, WorldPatchOp::SET, kernel::PropertyValue(static_cast<f64>(np.z))}));
                }
            } else {
                for (const auto& p : raw_boids.Patches()) {
                    static_cast<void>(out_patches.Push(p));
                }
            }
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }

    ErrorCode Shutdown() noexcept override {
        solver_.Clear();
        return ErrorCode::SUCCESS;
    }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kBoidsFlocking; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_boids"; }

private:
    DynamicsBindings b_;
    DynamicBoidsFlockingSolver solver_;
    u32 priority_{100};
};

class BuiltinAtmosphereWeatherDriver final : public IWorldDriver {
public:
    explicit BuiltinAtmosphereWeatherDriver(DynamicsBindings b) : b_(b) {}

    ErrorCode Initialize(const WorldDriverInitParams& params) noexcept override {
        priority_ = params.priority;
        return ErrorCode::SUCCESS;
    }

    ErrorCode Step(const WorldDriverContext& ctx, WorldPatchBatch& out_patches) noexcept override {
        if (!ctx.snapshot || ctx.delta_time <= 0.0) return ErrorCode::SUCCESS;
        try {
            const kernel::PersistentIdentity world_pid{b_.world_authority_entity};
            if (!ctx.snapshot->entities.contains(world_pid)) return ErrorCode::SUCCESS;
            const double cur_day = ReadRealField(ctx.snapshot, world_pid, b_.day_time_field, 0.25);
            const double speed = ReadRealField(ctx.snapshot, world_pid, b_.day_speed_field, 1.0);
            double next_day = cur_day + ctx.delta_time * 0.0005 * speed;
            while (next_day >= 1.0) next_day -= 1.0;
            while (next_day < 0.0) next_day += 1.0;
            static_cast<void>(out_patches.Push({
                world_pid, b_.day_time_field, WorldPatchOp::SET, kernel::PropertyValue(next_day)}));
            return ErrorCode::SUCCESS;
        } catch (...) {
            return ErrorCode::ERR_DRIVER_SANDBOX_VIOLATION;
        }
    }

    ErrorCode Shutdown() noexcept override { return ErrorCode::SUCCESS; }
    std::string_view GetCapabilityKey() const noexcept override { return CapabilityKeys::kAtmosphereWeather; }
    u32 GetPriority() const noexcept override { return priority_; }
    std::string_view GetDriverName() const noexcept override { return "worldloom_builtin_atmosphere_weather"; }

private:
    DynamicsBindings b_;
    u32 priority_{100};
};

} // namespace

ErrorCode RegisterDynamics(
    WorldCapabilityRouter& router,
    const DynamicsBindings& bindings,
    u32 default_priority
) {
    auto wants = [&](std::string_view key) -> bool {
        auto alias_matches = [&](std::string_view declared) -> bool {
            if (declared == key) return true;
            if (key == CapabilityKeys::kPhysicsCcd &&
                (declared == "worldloom.physics.ccd.v1" || declared == "physics.ccd")) return true;
            if (key == CapabilityKeys::kCellularFire &&
                (declared == "worldloom.fire.cellular.v1" || declared == "fire.cellular")) return true;
            if (key == CapabilityKeys::kHydrologyFlow &&
                (declared == "worldloom.hydrology.swe.v1" || declared == "hydrology.swe")) return true;
            if (key == CapabilityKeys::kVoxelFluid &&
                (declared == "worldloom.fluid.voxel.v1" || declared == "fluid.voxel")) return true;
            if (key == CapabilityKeys::kDynamicNavmesh &&
                (declared == "worldloom.ai.navmesh.v1" || declared == "ai.navmesh")) return true;
            if (key == CapabilityKeys::kBoidsFlocking &&
                (declared == "worldloom.ai.boids.v1" || declared == "ai.boids")) return true;
            if (key == CapabilityKeys::kAtmosphereWeather &&
                (declared == "worldloom.atmosphere.weather.v1" || declared == "atmosphere.weather")) return true;
            return false;
        };
        for (const auto& c : bindings.enabled_capabilities) {
            if (alias_matches(c)) return true;
        }
        return false;
    };
    auto add = [&](std::string_view key, std::shared_ptr<IWorldDriver> drv) -> ErrorCode {
        if (!wants(key)) return ErrorCode::SUCCESS;
        WorldDriverInitParams init{};
        init.capability_key = std::string(key);
        init.priority = default_priority;
        const ErrorCode irc = drv->Initialize(init);
        if (irc != ErrorCode::SUCCESS) return irc;
        return router.RegisterDriver(std::string(key), std::move(drv), default_priority,
            static_cast<u16>(CapabilityFlags::FLAG_BUILTIN) | static_cast<u16>(CapabilityFlags::FLAG_READS_ONLY_ACTIVE_ENTITIES));
    };

    ErrorCode rc = add(CapabilityKeys::kPhysicsCcd, std::make_shared<BuiltinGjkCcdDriver>(bindings));
    if (rc != ErrorCode::SUCCESS) return rc;
    rc = add(CapabilityKeys::kCellularFire, std::make_shared<BuiltinCellularFireDriver>(bindings));
    if (rc != ErrorCode::SUCCESS) return rc;
    rc = add(CapabilityKeys::kHydrologyFlow, std::make_shared<BuiltinHydrologySweDriver>(bindings));
    if (rc != ErrorCode::SUCCESS) return rc;
    rc = add(CapabilityKeys::kVoxelFluid, std::make_shared<BuiltinVoxelFluidDriver>(bindings));
    if (rc != ErrorCode::SUCCESS) return rc;
    rc = add(CapabilityKeys::kDynamicNavmesh, std::make_shared<BuiltinNavMeshDriver>(bindings));
    if (rc != ErrorCode::SUCCESS) return rc;
    rc = add(CapabilityKeys::kBoidsFlocking, std::make_shared<BuiltinBoidsDriver>(bindings));
    if (rc != ErrorCode::SUCCESS) return rc;
    rc = add(CapabilityKeys::kAtmosphereWeather, std::make_shared<BuiltinAtmosphereWeatherDriver>(bindings));
    return rc;
}

} // namespace worldloom::package::construction
