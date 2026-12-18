#pragma once

#include <worldloom/core/math.hpp>
#include <worldloom/core/types.hpp>
#include <worldloom/driver/minkowski_ccd.hpp>
#include <worldloom/external/command_validator.hpp>
#include <worldloom/external/world_stream_protocol.hpp>
#include <worldloom/kernel/world_runtime.hpp>
#include "models/construction.hpp"
#include <worldloom/sdk/v1/play.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <vector>

namespace worldloom::apps::construction {

// Kinematic button bitmask shared with Spec 26 CLIENT_INPUT_CMD (0x82) and generic client prediction
inline constexpr core::u32 kKinBtnJump         = 0x01u;
inline constexpr core::u32 kKinBtnSprint       = 0x02u;
inline constexpr core::u32 kKinBtnDropPlatform = 0x04u;
inline constexpr core::u32 kKinBtnGlide        = 0x08u;
inline constexpr core::u32 kKinBtnGrapple      = 0x10u;
inline constexpr core::u32 kKinBtnCrouch       = 0x20u;

// Kinematic pose state flags carried in SERVER_POSE_SNAPSHOT (0x07)
inline constexpr core::u32 kKinFlagOnGround    = 0x01u;
inline constexpr core::u32 kKinFlagInFluid     = 0x02u;
inline constexpr core::u32 kKinFlagOnClimbable = 0x04u;
inline constexpr core::u32 kKinFlagGliding     = 0x08u;
inline constexpr core::u32 kKinFlagGrappling   = 0x10u;
inline constexpr core::u32 kKinFlagSprinting   = 0x20u;

struct KinematicActorState : LivePose {
    KinematicActorState() {pos={0.0f,36.0f,0.0f};}
    core::u64 entity_id{0};
    bool is_3d{true};
    core::float3 vel{0.0f, 0.0f, 0.0f};
    core::float3 committed_pos{};
    core::float3 half_extents{0.35f, 0.90f, 0.35f};
    core::f32 pitch{0.0f};
    core::f32 move_speed{6.0f};
    core::f32 sprint_mult{1.45f};
    core::f32 jump_speed{8.8f};
    core::f32 coyote_timer{0.0f};
    core::f32 jump_buffer_timer{0.0f};
    core::f32 fall_peak_y{0.0f};
    core::f32 pending_fall_distance{0.0f};
    bool alive{true};
    bool on_ground{false};
    bool in_fluid{false};
    bool on_climbable{false};
    bool gliding{false};
    bool grappling{false};
    bool air_jump_used{false};
    bool prev_jump_held{false};
    bool has_wings{false};
    bool has_grapple{false};
    bool has_double_jump{true};
    core::i32 wing_ticks{0};
    core::i32 wing_ticks_max{90};
    core::float3 grapple_anchor{0.0f, 0.0f, 0.0f};
    core::u32 state_flags{0};
    core::u16 selected_slot{0};
    core::u32 consecutive_idle_ticks{0};
    bool dirty_since_sync{false};
    core::u64 last_sync_ms{0};
    std::deque<external::WorldStreamClientInput> pending_inputs{};
};

class KinematicSimulationLayer final:public MotionDriver {
    core::f32 gravity_{1.f};
public:
    [[nodiscard]] std::unique_ptr<MotionDriver> Clone() const override {
        return std::make_unique<KinematicSimulationLayer>(*this);
    }
    [[nodiscard]] core::f32 Gravity() const noexcept {return gravity_;}
    void ClearInput(core::u64 actor) override {
        if (auto* state=FindActorMut(actor)) state->pending_inputs.clear();
    }
    void RefreshActor(core::u64 actor,const kernel::WorldSnapshot& snapshot,core::u64 now) override {
        if (auto* state=FindActorMut(actor)) {
            state->dirty_since_sync=false;
            AttachOrSyncActor(actor,state->conn_id,state->is_3d,snapshot,now);
        }
    }
    void Sync(const kernel::WorldSnapshot& snap,const package::PackageContext& context) override {
        const auto& state=dynamic_cast<const package::construction::GenericWorldSharedState&>(context);
        if (const auto value=snap.ReadField(kernel::PersistentIdentity{10},package::construction::GenericWorldFields::kGravityScale)) {
            if (const auto* scale=std::get_if<core::f64>(&value->StorageValue());scale && std::isfinite(*scale) && *scale>0.05)
                gravity_=static_cast<core::f32>(*scale);
        }
        SyncActorsFromSnapshot(snap,state.catalog.get());
    }
    void Step(core::f32 dt,const package::IWorldSpatialProjectionAdapter* projection) override {
        StepAll(dt,projection,gravity_);
    }
    std::size_t FlushScheduled(kernel::WorldRuntime& runtime,core::u64 now) override {
        const auto immediate=FlushUrgentFallsToRuntime(runtime,now);
        return immediate+FlushDuePosesToRuntime(runtime,now,kDefaultPeriodicSyncMs);
    }
    static constexpr core::u64 kDefaultPeriodicSyncMs = 1500ULL;
    static constexpr std::size_t kMaxPendingInputsPerActor = 128u;

    KinematicSimulationLayer() {
        external::CommandValidationPolicy pol;
        pol.enforce_world_bounds = false;
        pol.max_speed_limit = 2.5f; // normalized input vector <= sqrt(2) + margin
        pol.dedup_window_size = 2048u;
        validator_.SetPolicy(pol);
    }

    void AttachOrSyncActor(
        core::u64 entity_id,
        core::u64 conn_id,
        bool is_3d,
        const kernel::WorldSnapshot& snap,
        core::u64 now_ms
    ) override {
        using namespace package::construction::GenericWorldFields;
        auto& st = actors_[entity_id];
        const bool is_new = (st.entity_id == 0);
        st.entity_id = entity_id;
        st.conn_id = conn_id;
        st.is_3d = is_3d;
        if (is_new) {
            st.half_extents = is_3d ? core::float3{0.35f, 0.90f, 0.35f} : core::float3{0.35f, 0.90f, 0.35f};
            st.last_sync_ms = now_ms;
        }
        auto read_f = [&](core::u32 fid, core::f32 fallback) -> core::f32 {
            const auto v = snap.ReadField(kernel::PersistentIdentity{entity_id}, fid);
            if (!v) return fallback;
            if (const auto* d = std::get_if<core::f64>(&v->StorageValue()); d && std::isfinite(*d)) {
                return static_cast<core::f32>(*d);
            }
            if (const auto* iv = std::get_if<core::i64>(&v->StorageValue())) {
                return static_cast<core::f32>(*iv);
            }
            return fallback;
        };
        if (is_new || !st.dirty_since_sync) {
            st.pos.x = read_f(kPosX, st.pos.x);
            st.pos.y = read_f(kPosY, st.pos.y);
            st.pos.z = is_3d ? read_f(kPosZ, st.pos.z) : 0.0f;
            st.vel.x = read_f(kVelX, 0.0f);
            st.vel.y = read_f(kVelY, 0.0f);
            st.vel.z = is_3d ? read_f(kVelZ, 0.0f) : 0.0f;
            st.yaw = read_f(kYaw, st.yaw);
            st.pitch = read_f(kPitch, st.pitch);
            st.fall_peak_y = st.pos.y;
            st.committed_pos = st.pos;
        }
        if (const auto av = snap.ReadField(kernel::PersistentIdentity{entity_id}, kAlive)) {
            if (const auto* b = std::get_if<bool>(&av->StorageValue())) st.alive = *b;
        }
    }

    // Sync authoritative vitals (kAlive) & mobility gear (wings / grapple / wing_ticks) from committed snapshot
    void SyncActorsFromSnapshot(
        const kernel::WorldSnapshot& snap,
        const package::construction::GenericContentCatalog* cat
    ) {
        using namespace package::construction::GenericWorldFields;
        using namespace package::construction::GenericWorldRelations;
        for (auto& [eid, st] : actors_) {
            const kernel::PersistentIdentity pid{eid};
            if (!snap.HasEntity(pid)) continue;
            const auto coordinate = [&](core::u32 field, core::f32 fallback) {
                const auto value = snap.ReadField(pid, field);
                const auto* number = value ? std::get_if<core::f64>(&value->StorageValue()) : nullptr;
                return number ? static_cast<core::f32>(*number) : fallback;
            };
            const core::float3 committed{coordinate(kPosX, st.committed_pos.x), coordinate(kPosY, st.committed_pos.y),
                st.is_3d ? coordinate(kPosZ, st.committed_pos.z) : 0.0f};
            if (committed.x != st.committed_pos.x || committed.y != st.committed_pos.y || committed.z != st.committed_pos.z) {
                st.pos = st.committed_pos = committed;
                st.vel = {coordinate(kVelX, 0), coordinate(kVelY, 0), st.is_3d ? coordinate(kVelZ, 0) : 0.0f};
                st.fall_peak_y = committed.y;
                st.pending_fall_distance = 0;
                st.dirty_since_sync = false;
            }
            if (const auto av = snap.ReadField(pid, kAlive)) {
                if (const auto* b = std::get_if<bool>(&av->StorageValue())) {
                    const bool was_dead = !st.alive;
                    st.alive = *b;
                    if (!st.alive) {
                        st.vel = {0.0f, 0.0f, 0.0f};
                        st.pending_inputs.clear();
                    } else if (was_dead) {
                        // Respawned: snap pose to authoritative spawn coordinates
                        if (const auto vx = snap.ReadField(pid, kPosX); vx && std::holds_alternative<core::f64>(vx->StorageValue()))
                            st.pos.x = static_cast<core::f32>(std::get<core::f64>(vx->StorageValue()));
                        if (const auto vy = snap.ReadField(pid, kPosY); vy && std::holds_alternative<core::f64>(vy->StorageValue()))
                            st.pos.y = static_cast<core::f32>(std::get<core::f64>(vy->StorageValue()));
                        if (st.is_3d) {
                            if (const auto vz = snap.ReadField(pid, kPosZ); vz && std::holds_alternative<core::f64>(vz->StorageValue()))
                                st.pos.z = static_cast<core::f32>(std::get<core::f64>(vz->StorageValue()));
                        }
                        st.fall_peak_y = st.pos.y;
                        st.pending_fall_distance = 0.0f;
                        st.dirty_since_sync = false;
                    }
                }
            }
            bool found_wings = false, found_grapple = false;
            bool can_double_jump = cat == nullptr, can_sprint = cat == nullptr || st.is_3d;
            if (cat) {
                st.move_speed = 6.0f;
                const auto bonus = snap.ReadField(pid, kArmorSetBonus);
                const auto* name = bonus ? std::get_if<std::string>(&bonus->StorageValue()) : nullptr;
                if (name) {
                    if (const auto* armor = cat->FindArmorSet(*name)) st.move_speed *= static_cast<core::f32>(armor->bonus_speed_mult);
                }
            }
            if (cat && snap.relations.IsPresent() && snap.relations.Get()) {
                for (const auto& [_, rf] : snap.relations.Get()->facts) {
                    if (rf.closed.has_value() || rf.IsCancelled()) continue;
                    if (rf.spec.type.type_id != kRelEquipped.type_id) continue;
                    kernel::PersistentIdentity holder{}, item_e{};
                    for (const auto& ep : rf.spec.endpoints) {
                        if (ep.role_id == 1) holder = ep.entity;
                        else if (ep.role_id == 2) item_e = ep.entity;
                    }
                    if (holder != pid || !item_e.IsValid()) continue;
                    const auto iid_v = snap.ReadField(item_e, kItemId);
                    if (!iid_v || !std::holds_alternative<core::i64>(iid_v->StorageValue())) continue;
                    const auto* idef = cat->FindItem(static_cast<std::uint16_t>(std::get<core::i64>(iid_v->StorageValue())));
                    if (!idef) continue;
                    can_sprint |= idef->accessory_effect == "sprint";
                    can_double_jump |= idef->accessory_effect == "double_jump";
                    if (idef->accessory_effect=="wings") {
                        found_wings=true;
                        st.wing_ticks_max=90;
                    }
                    if (idef->accessory_effect=="grapple") {
                        found_grapple = true;
                    }
                }
            }
            st.has_wings = found_wings;
            st.has_grapple = found_grapple;
            if (cat) {
                st.has_double_jump = can_double_jump;
                st.sprint_mult = can_sprint ? 1.45f : 1.0f;
            }
        }
    }

    void DetachActor(core::u64 entity_id) override {
        actors_.erase(entity_id);
    }

    [[nodiscard]] const KinematicActorState* FindActor(core::u64 entity_id) const noexcept override {
        const auto it = actors_.find(entity_id);
        return it == actors_.end() ? nullptr : &it->second;
    }

    [[nodiscard]] KinematicActorState* FindActorMut(core::u64 entity_id) noexcept {
        const auto it = actors_.find(entity_id);
        return it == actors_.end() ? nullptr : &it->second;
    }

    [[nodiscard]] bool EnqueueValidatedInput(
        core::u64 conn_id,
        core::u64 entity_id,
        const external::WorldStreamClientInput& input
    ) override {
        auto it = actors_.find(entity_id);
        if (it == actors_.end()) return false;
        auto& st = it->second;

        // Reject stale or duplicate input sequence numbers early
        if (input.input_seq == 0 || input.input_seq <= st.last_acked_input_seq) {
            ++rejected_inputs_;
            return false;
        }
        if (!std::isfinite(input.move_x) || !std::isfinite(input.move_y) || !std::isfinite(input.move_z) ||
            !std::isfinite(input.yaw) || !std::isfinite(input.pitch)) {
            ++rejected_inputs_;
            return false;
        }

        // Validate through real WorldLoom CommandDeserializerValidator (CRC16 + NaN/Inf + speed + replay dedup)
        external::ParsedMoveIntent mv{};
        mv.dx = input.move_x;
        mv.dy = st.is_3d ? input.move_z : input.move_y;
        mv.target_angle_rad = input.yaw;
        mv.action_flags = input.buttons_mask;

        std::array<core::u8, sizeof(external::CommandPduHeaderPOD) + sizeof(mv)> pdu{};
        external::CommandPduHeaderPOD hdr{};
        hdr.magic = external::CommandDeserializerValidator::kMagicWord;
        hdr.version = external::CommandDeserializerValidator::kProtocolVersion;
        hdr.cmd_type = static_cast<core::u16>(external::CommandType::CMD_MOVE_INTENT);
        hdr.seq_id = input.input_seq;
        hdr.sender_guid = entity_id;
        hdr.payload_len = static_cast<core::u16>(sizeof(mv));
        hdr.checksum_crc16 = external::CommandDeserializerValidator::ComputeCRC16(
            std::span<const core::u8>(reinterpret_cast<const core::u8*>(&mv), sizeof(mv)));
        std::memcpy(pdu.data(), &hdr, sizeof(hdr));
        std::memcpy(pdu.data() + sizeof(hdr), &mv, sizeof(mv));

        external::ParsedCommandContextPOD parsed{};
        if (!validator_.DeserializeAndValidate(pdu, static_cast<core::u32>(conn_id & 0xFFFFFFFFu), parsed)) {
            ++rejected_inputs_;
            return false;
        }

        if (st.pending_inputs.size() >= kMaxPendingInputsPerActor) {
            st.pending_inputs.pop_front();
        }
        st.pending_inputs.push_back(input);
        ++accepted_inputs_;
        return true;
    }

    static driver::VoxelCellInfo CellInfo(const package::SpatialCellQueryResult& q) noexcept {
            driver::VoxelCellInfo info{};
            info.material_id = q.fluid ? static_cast<core::u16>(q.fluid_type) : (q.solid ? 1u : 0u);
            if (q.hazardous) {
                info.solidity = driver::VoxelSolidity::HAZARD;
            } else if (q.solid) {
                info.solidity = driver::VoxelSolidity::SOLID;
            } else if (q.platform) {
                info.solidity = driver::VoxelSolidity::ONE_WAY_PLATFORM;
            } else if (q.climbable) {
                info.solidity = driver::VoxelSolidity::CLIMBABLE;
            } else if (q.fluid) {
                info.solidity = driver::VoxelSolidity::FLUID;
            } else {
                info.solidity = driver::VoxelSolidity::EMPTY;
            }
            return info;
    }

    static void ProjectControl(KinematicActorState& state,external::WorldStreamClientInput input,
                               unsigned frames,core::f32 gravity,const driver::VoxelSampler3D& cells,
                               const driver::VoxelSampler2D& plane) {
        input.yaw=state.yaw;
        input.pitch=state.pitch;
        input.selected_slot=state.selected_slot;
        for (unsigned index=0;index<frames;++index) {
            input.input_seq=index+1;
            StepSingleActor(state,input,1.0f/60.0f,std::clamp(gravity,0.1f,4.0f),true,cells,plane,true);
            input.buttons_mask&=~kKinBtnJump;
        }
    }

    void StepAll(
        core::f32 dt,
        const package::IWorldSpatialProjectionAdapter* projection,
        core::f32 gravity_scale = 1.0f
    ) {
        if (dt <= 0.0f || !std::isfinite(dt)) return;
        const core::f32 clamped_dt = std::clamp(dt, 0.001f, 0.1f);
        const core::f32 g_scale = std::clamp(gravity_scale, 0.1f, 4.0f);

        const driver::VoxelSampler3D sampler3 = [projection](core::i32 x, core::i32 y, core::i32 z) {
            if (!projection || !projection->IsSpatial()) return driver::VoxelCellInfo{};
            return CellInfo(projection->QueryCell(x, y, z));
        };
        const driver::VoxelSampler2D sampler2 = [projection](core::i32 x, core::i32 y) {
            if (!projection || !projection->IsSpatial()) return driver::VoxelCellInfo{};
            return CellInfo(projection->QueryCell(x, y, 0));
        };

        for (auto& [_, st] : actors_) {
            if (!st.alive) {
                st.pending_inputs.clear();
                st.vel = {0.0f, 0.0f, 0.0f};
                continue;
            }
            // Drain queued client inputs (fixed dt each so client prediction matches 1:1).
            // Tolerate up to 3 empty ticks (~50ms) of browser/OS timer jitter before injecting an idle step.
            if (st.pending_inputs.empty()) {
                ++st.consecutive_idle_ticks;
                if (st.consecutive_idle_ticks >= 4u) {
                    external::WorldStreamClientInput idle{};
                    idle.yaw = st.yaw;
                    idle.pitch = st.pitch;
                    StepSingleActor(st, idle, clamped_dt, g_scale, projection != nullptr && projection->IsSpatial(), sampler3, sampler2, false);
                }
            } else {
                st.consecutive_idle_ticks = 0;
                int steps_this_tick = 0;
                while (!st.pending_inputs.empty() && steps_this_tick < 16) {
                    const auto inp = st.pending_inputs.front();
                    st.pending_inputs.pop_front();
                    StepSingleActor(st, inp, clamped_dt, g_scale, projection != nullptr && projection->IsSpatial(), sampler3, sampler2, true);
                    ++steps_this_tick;
                }
            }
        }
        ++total_kinematic_steps_;
    }

    [[nodiscard]] external::WorldStreamPoseSnapshot BuildPoseSnapshot(
        core::u64 server_tick,
        core::u64 world_revision
    ) const override {
        external::WorldStreamPoseSnapshot snap;
        snap.server_tick = server_tick;
        snap.world_revision = world_revision;
        snap.poses.reserve(actors_.size());
        for (const auto& [_, st] : actors_) {
            external::WorldStreamPoseEntry e;
            e.entity_id = st.entity_id;
            e.acked_input_seq = st.last_acked_input_seq;
            e.x = st.pos.x;
            e.y = st.pos.y;
            e.z = st.pos.z;
            e.vx = st.vel.x;
            e.vy = st.vel.y;
            e.vz = st.vel.z;
            e.yaw = st.yaw;
            e.pitch = st.pitch;
            e.state_flags = st.state_flags;
            snap.poses.push_back(e);
        }
        return snap;
    }

    // Causal Sync Boundary flush: writes authoritative pose fields into WorldRuntime OCC tx (ZERO spam during movement!)
    bool FlushActorPoseToRuntime(
        core::u64 entity_id,
        kernel::WorldRuntime& rt,
        core::u64 now_ms
    ) override {
        auto it = actors_.find(entity_id);
        if (it == actors_.end() || !it->second.dirty_since_sync || !rt.HasEntity({entity_id})) return false;
        std::array<KinematicActorState*, 1> actor{&it->second};
        return CommitPoses(rt, now_ms, actor) != 0;
    }

    std::size_t FlushDuePosesToRuntime(kernel::WorldRuntime& rt, core::u64 now_ms,
                                      core::u64 interval_ms = kDefaultPeriodicSyncMs) {
        return FlushMatching(rt, now_ms, [&](const auto& st) { return now_ms >= st.last_sync_ms + interval_ms; });
    }

    std::size_t FlushUrgentFallsToRuntime(kernel::WorldRuntime& rt, core::u64 now_ms) {
        return FlushMatching(rt, now_ms, [](const auto& st) { return st.pending_fall_distance >= 3.5f; });
    }

    std::size_t FlushAllDirtyPosesToRuntime(kernel::WorldRuntime& rt, core::u64 now_ms) override {
        return FlushMatching(rt, now_ms, [](const auto&) { return true; });
    }

    [[nodiscard]] bool HasPendingPoses(const kernel::WorldRuntime& rt) const override {
        for (const auto& [id, actor] : actors_)
            if (actor.dirty_since_sync && rt.HasEntity({id})) return true;
        return false;
    }

    [[nodiscard]] core::u64 TotalKinematicSteps() const noexcept override { return total_kinematic_steps_; }
    [[nodiscard]] core::u64 TotalCausalFlushes() const noexcept override { return total_causal_flushes_; }
    [[nodiscard]] core::u64 AcceptedInputs() const noexcept { return accepted_inputs_; }
    [[nodiscard]] core::u64 RejectedInputs() const noexcept { return rejected_inputs_; }
    [[nodiscard]] std::size_t ActiveActorCount() const noexcept override { return actors_.size(); }

private:
    template<class Predicate>
    std::size_t FlushMatching(kernel::WorldRuntime& rt, core::u64 now_ms, Predicate due) {
        std::vector<KinematicActorState*> pending;
        for (auto& [id, st] : actors_)
            if (st.dirty_since_sync && due(st) && rt.HasEntity({id})) pending.push_back(&st);
        return CommitPoses(rt, now_ms, pending);
    }

    std::size_t CommitPoses(kernel::WorldRuntime& rt, core::u64 now_ms, std::span<KinematicActorState* const> actors) {
        using namespace package::construction::GenericWorldFields;
        if (actors.empty()) return 0;
        auto tx = rt.BeginTransaction();
        for (const auto* st : actors) {
            const kernel::PersistentIdentity id{st->entity_id};
            const auto set = [&](core::u32 field, auto value) {
                return rt.SetFieldInTx(tx, id, field, kernel::PropertyValue(value)) == core::ErrorCode::SUCCESS;
            };
            if (!set(kPosX, static_cast<double>(st->pos.x)) || !set(kPosY, static_cast<double>(st->pos.y)) ||
                !set(kPosZ, static_cast<double>(st->pos.z)) || !set(kVelX, static_cast<double>(st->vel.x)) ||
                !set(kVelY, static_cast<double>(st->vel.y)) || !set(kVelZ, static_cast<double>(st->vel.z)) ||
                !set(kYaw, static_cast<double>(st->yaw)) || !set(kPitch, static_cast<double>(st->pitch)) ||
                !set(kGrounded, st->on_ground) || !set(kInputSeq, static_cast<core::i64>(st->last_acked_input_seq)) ||
                !set(kWingTicks, static_cast<core::i64>(st->wing_ticks)) ||
                (st->pending_fall_distance > 0 && !set(kFallDistance, static_cast<double>(st->pending_fall_distance)))) return 0;
        }
        if (rt.CommitTransaction(tx) != core::ErrorCode::SUCCESS) return 0;
        for (auto* st : actors) {
            st->committed_pos = st->pos;
            st->dirty_since_sync = false;
            st->pending_fall_distance = 0;
            st->last_sync_ms = now_ms;
        }
        total_causal_flushes_ += actors.size();
        return actors.size();
    }

    static void StepSingleActor(
        KinematicActorState& st,
        const external::WorldStreamClientInput& inp,
        core::f32 dt,
        core::f32 gravity_scale,
        bool has_spatial_world,
        const driver::VoxelSampler3D& sampler3,
        const driver::VoxelSampler2D& sampler2,
        bool has_input_seq
    ) {
        if (has_input_seq) {
            st.last_acked_input_seq = std::max(st.last_acked_input_seq, inp.input_seq);
            st.yaw = inp.yaw;
            st.pitch = inp.pitch;
            st.selected_slot = inp.selected_slot;
        }

        const bool sprint = (inp.buttons_mask & kKinBtnSprint) != 0u;
        const bool jump_pressed = (inp.buttons_mask & kKinBtnJump) != 0u;
        const bool drop_plat = (inp.buttons_mask & kKinBtnDropPlatform) != 0u;
        const bool glide_req = (inp.buttons_mask & kKinBtnGlide) != 0u;
        const bool grapple_req = (inp.buttons_mask & kKinBtnGrapple) != 0u;

        const core::f32 speed=st.move_speed*((inp.buttons_mask&kKinBtnCrouch)?0.42f:sprint?st.sprint_mult:1.f);

        const bool jump_rising = jump_pressed && !st.prev_jump_held;
        st.prev_jump_held = jump_pressed;
        if (st.on_ground) {
            st.coyote_timer = 0.12f;
            st.air_jump_used = false;
            st.wing_ticks = st.wing_ticks_max;
        } else {
            st.coyote_timer = std::max(0.0f, st.coyote_timer - dt);
        }
        if (jump_pressed) {
            st.jump_buffer_timer = 0.12f;
        } else {
            st.jump_buffer_timer = std::max(0.0f, st.jump_buffer_timer - dt);
        }

        const core::float3 prev_pos = st.pos;

        if (!has_spatial_world) {
            // Non-spatial / open kinematic integration
            st.vel.x = std::clamp(inp.move_x, -1.0f, 1.0f) * speed;
            st.vel.y = std::clamp(inp.move_y, -1.0f, 1.0f) * speed;
            st.vel.z = st.is_3d ? std::clamp(inp.move_z, -1.0f, 1.0f) * speed : 0.0f;
            st.pos = st.pos + st.vel * dt;
            st.on_ground = true;
            st.dirty_since_sync = st.dirty_since_sync || has_input_seq;
            st.state_flags = kKinFlagOnGround | (sprint ? kKinFlagSprinting : 0u);
            return;
        }

        if (st.is_3d) {
            // Normalize horizontal input intent
            core::f32 ix = std::clamp(inp.move_x, -1.0f, 1.0f);
            core::f32 iz = std::clamp(inp.move_z, -1.0f, 1.0f);
            const core::f32 ilen = std::sqrt(ix * ix + iz * iz);
            if (ilen > 1.0f) { ix /= ilen; iz /= ilen; }
            st.vel.x = ix * speed;
            st.vel.z = iz * speed;

            if (st.in_fluid) {
                st.vel.y = jump_pressed ? 4.2f : std::max(-3.5f, st.vel.y - 6.0f * gravity_scale * dt);
            } else {
                if (st.jump_buffer_timer > 0.0f && st.coyote_timer > 0.0f) {
                    st.vel.y = st.jump_speed;
                    st.on_ground = false;
                    st.coyote_timer = 0.0f;
                    st.jump_buffer_timer = 0.0f;
                }
                const core::f32 grav = -20.0f * gravity_scale;
                st.vel.y += grav * dt;
                if (glide_req && st.vel.y < -2.4f) {
                    st.vel.y = -2.4f;
                    st.gliding = true;
                } else {
                    st.gliding = false;
                }
                st.vel.y = std::max(st.vel.y, -48.0f);
            }

            const auto res = driver::SweptAABB3D::MoveAndSlide(
                st.pos, st.half_extents, st.vel, dt, sampler3, 0.55f);
            const bool landed = (!st.on_ground && res.on_ground);
            if (res.new_pos.y > st.fall_peak_y || res.in_fluid || st.gliding) {
                st.fall_peak_y = res.new_pos.y;
            }
            if (landed) {
                const core::f32 drop = st.fall_peak_y - res.new_pos.y;
                if (drop > 3.5f) {
                    st.pending_fall_distance = std::max(st.pending_fall_distance, drop);
                }
                st.fall_peak_y = res.new_pos.y;
            }
            st.pos = res.new_pos;
            st.vel = res.new_vel;
            st.on_ground = res.on_ground;
            st.in_fluid = res.in_fluid;
            st.on_climbable = false;
            st.grappling = false;
        } else {
            // 2D side-scrolling swept AABB in Y-down strata coordinates (y=0 sky, +Y downward into ground)
            const core::f32 ix = std::clamp(inp.move_x, -1.0f, 1.0f);
            const core::f32 iy = std::clamp(inp.move_y, -1.0f, 1.0f);
            st.vel.x = ix * speed;
            st.vel.z = 0.0f;

            if (grapple_req && st.has_grapple && !st.grappling) {
                const core::f32 dx = std::cos(st.yaw);
                const core::f32 dy = std::sin(st.yaw);
                for (int step = 1; step <= 14; ++step) {
                    const core::f32 px = st.pos.x + dx * static_cast<core::f32>(step);
                    const core::f32 py = st.pos.y + dy * static_cast<core::f32>(step);
                    const auto cell = sampler2(static_cast<core::i32>(std::floor(px)),
                                               static_cast<core::i32>(std::floor(py)));
                    if (cell.solidity == driver::VoxelSolidity::SOLID) {
                        st.grappling = true;
                        st.grapple_anchor = core::float3{px, py, 0.0f};
                        break;
                    }
                }
            } else if (!grapple_req || !st.has_grapple) {
                st.grappling = false;
            }

            if (st.grappling) {
                const core::float3 to_a = st.grapple_anchor - st.pos;
                const core::f32 dist = std::sqrt(to_a.x * to_a.x + to_a.y * to_a.y);
                if (dist > 0.6f) {
                    st.vel.x = (to_a.x / dist) * 14.0f;
                    st.vel.y = (to_a.y / dist) * 14.0f;
                } else {
                    st.vel.x = 0.0f;
                    st.vel.y = 0.0f;
                }
                st.gliding = false;
            } else if (st.on_climbable) {
                st.vel.y = iy * 4.8f;
                st.gliding = false;
            } else if (st.in_fluid) {
                st.vel.y = jump_pressed ? -4.5f : std::min(3.5f, st.vel.y + 7.0f * gravity_scale * dt);
                st.gliding = false;
            } else {
                if (st.jump_buffer_timer > 0.0f && st.coyote_timer > 0.0f) {
                    st.vel.y = -(st.jump_speed * 1.08f);
                    st.on_ground = false;
                    st.coyote_timer = 0.0f;
                    st.jump_buffer_timer = 0.0f;
                } else if (jump_rising && st.has_double_jump && !st.on_ground && !st.air_jump_used) {
                    // 2D double-jump (二段跳) on rising jump edge while airborne
                    st.vel.y = -(st.jump_speed * 0.96f);
                    st.air_jump_used = true;
                    st.fall_peak_y = st.pos.y;
                }
                st.vel.y += (24.0f * gravity_scale) * dt;
                if (glide_req && st.has_wings && st.wing_ticks > 0 && st.vel.y > 2.2f) {
                    st.vel.y = 2.2f;
                    st.gliding = true;
                    --st.wing_ticks;
                } else {
                    st.gliding = false;
                }
                st.vel.y = std::min(st.vel.y, 48.0f);
            }

            // Map Y-down world [ty, ty+1] <-> Y-up SweptAABB2D [uy, uy+1] via y_up = -y_down, ty = -uy - 1
            const driver::VoxelSampler2D sampler2_up = [&sampler2](core::i32 x, core::i32 uy) {
                return sampler2(x, -uy - 1);
            };
            const auto res = driver::SweptAABB2D::MoveAndSlide(
                core::float2{st.pos.x, -st.pos.y},
                core::float2{st.half_extents.x, st.half_extents.y},
                core::float2{st.vel.x, -st.vel.y},
                dt,
                sampler2_up,
                drop_plat);
            const core::f32 new_y_down = -res.new_pos.y;
            const core::f32 new_vy_down = -res.new_vel.y;
            const bool landed = (!st.on_ground && res.on_ground);
            if (new_y_down < st.fall_peak_y || res.in_fluid || res.on_climbable || st.gliding || st.grappling) {
                st.fall_peak_y = new_y_down;
            }
            if (landed) {
                const core::f32 drop = new_y_down - st.fall_peak_y;
                if (drop > 4.0f) {
                    st.pending_fall_distance = std::max(st.pending_fall_distance, drop);
                }
                st.fall_peak_y = new_y_down;
            }
            st.pos = core::float3{res.new_pos.x, new_y_down, 0.0f};
            st.vel = core::float3{res.new_vel.x, new_vy_down, 0.0f};
            st.on_ground = res.on_ground;
            st.in_fluid = res.in_fluid;
            st.on_climbable = res.on_climbable;
        }

        const core::float3 delta = st.pos - prev_pos;
        const bool moved = (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z) > 1e-8f;
        if (moved || has_input_seq) {
            st.dirty_since_sync = true;
        }

        st.state_flags = 0u;
        if (st.on_ground) st.state_flags |= kKinFlagOnGround;
        if (st.in_fluid) st.state_flags |= kKinFlagInFluid;
        if (st.on_climbable) st.state_flags |= kKinFlagOnClimbable;
        if (st.gliding) st.state_flags |= kKinFlagGliding;
        if (st.grappling) st.state_flags |= kKinFlagGrappling;
        if (sprint) st.state_flags |= kKinFlagSprinting;
    }

    external::CommandDeserializerValidator validator_{};
    std::map<core::u64, KinematicActorState> actors_{};
    core::u64 total_kinematic_steps_{0};
    core::u64 total_causal_flushes_{0};
    core::u64 accepted_inputs_{0};
    core::u64 rejected_inputs_{0};
};

} // namespace worldloom::apps::construction
