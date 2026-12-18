#pragma once

#include <worldloom/package/extension_toolchain.hpp>

namespace worldloom::package::construction {

inline constexpr std::string_view extension_id="construction.v1";

inline constexpr std::string_view kBuiltinCapabilitySpatialTerrain        = "worldloom.model.spatial_terrain.v1";
inline constexpr std::string_view kBuiltinCapabilitySpatialEdit           = "worldloom.model.spatial_edit.v1";
inline constexpr std::string_view kBuiltinCapabilityKinematicsVitals      = "worldloom.model.kinematics_vitals.v1";
inline constexpr std::string_view kBuiltinCapabilityCellularCircuit       = "worldloom.model.cellular_circuit.v1";
inline constexpr std::string_view kBuiltinCapabilityContainerCraftEconomy = "worldloom.model.container_craft_economy.v1";
inline constexpr std::string_view kBuiltinCapabilityEcologyCognition      = "worldloom.model.ecology_cognition.v1";
inline constexpr std::string_view kBuiltinCapabilityCombatProjectilePortal= "worldloom.model.combat_projectile_portal.v1";
inline constexpr std::string_view kBuiltinCapabilitySpatialProjection     = "worldloom.model.spatial_projection.v1";

inline constexpr std::array<std::string_view, 8> kBuiltinGenericCapabilityIds = {
    kBuiltinCapabilitySpatialTerrain,
    kBuiltinCapabilitySpatialEdit,
    kBuiltinCapabilityKinematicsVitals,
    kBuiltinCapabilityCellularCircuit,
    kBuiltinCapabilityContainerCraftEconomy,
    kBuiltinCapabilityEcologyCognition,
    kBuiltinCapabilityCombatProjectilePortal,
    kBuiltinCapabilitySpatialProjection,
};

namespace GenericWorldFields {
    // Component "meta"
    inline constexpr std::uint32_t kClassTag          = 1;
    inline constexpr std::uint32_t kAlive             = 2;
    inline constexpr std::uint32_t kName              = 3;
    inline constexpr std::uint32_t kSubKind           = 4;
    inline constexpr std::uint32_t kVisibilityTier    = 5;
    // Component "world" (on world_authority entity {10})
    inline constexpr std::uint32_t kSeedText          = 10;
    inline constexpr std::uint32_t kSeedU64           = 11;
    inline constexpr std::uint32_t kDimensions        = 12;
    inline constexpr std::uint32_t kWorldWidth        = 13;
    inline constexpr std::uint32_t kWorldHeight       = 14;
    inline constexpr std::uint32_t kWorldTick         = 15;
    inline constexpr std::uint32_t kDayTime           = 16;
    inline constexpr std::uint32_t kWeather           = 17;
    inline constexpr std::uint32_t kGravityScale      = 18;
    inline constexpr std::uint32_t kDaySpeed          = 19;
    inline constexpr std::uint32_t kFireSpread        = 20;
    inline constexpr std::uint32_t kMobSpawn          = 21;
    inline constexpr std::uint32_t kPvpEnabled        = 22;
    inline constexpr std::uint32_t kAwakenedMode      = 23;
    inline constexpr std::uint32_t kDefeatedBossesCsv = 24;
    inline constexpr std::uint32_t kActiveFiresCount  = 25;
    inline constexpr std::uint32_t kRecentChat        = 26;
    inline constexpr std::uint32_t kRecentAudioCue    = 27;
    inline constexpr std::uint32_t kPortalLedgerCsv   = 28;
    inline constexpr std::uint32_t kContentCatalogRef = 29;
    // Component "spatial"
    inline constexpr std::uint32_t kPosX              = 30;
    inline constexpr std::uint32_t kPosY              = 31;
    inline constexpr std::uint32_t kPosZ              = 32;
    inline constexpr std::uint32_t kVelX              = 33;
    inline constexpr std::uint32_t kVelY              = 34;
    inline constexpr std::uint32_t kVelZ              = 35;
    inline constexpr std::uint32_t kHalfX             = 36;
    inline constexpr std::uint32_t kHalfY             = 37;
    inline constexpr std::uint32_t kHalfZ             = 38;
    inline constexpr std::uint32_t kYaw               = 39;
    inline constexpr std::uint32_t kPitch             = 40;
    inline constexpr std::uint32_t kGrounded          = 41;
    inline constexpr std::uint32_t kSpawnX            = 42;
    inline constexpr std::uint32_t kSpawnY            = 43;
    inline constexpr std::uint32_t kSpawnZ            = 44;
    inline constexpr std::uint32_t kGameMode          = 45;
    inline constexpr std::uint32_t kPresenceState     = 46;
    // Component "vitality"
    inline constexpr std::uint32_t kHp                = 50;
    inline constexpr std::uint32_t kMaxHp             = 51;
    inline constexpr std::uint32_t kMana              = 52;
    inline constexpr std::uint32_t kMaxMana           = 53;
    inline constexpr std::uint32_t kHunger            = 54;
    inline constexpr std::uint32_t kMaxHunger         = 55;
    inline constexpr std::uint32_t kBreath            = 56;
    inline constexpr std::uint32_t kFallDistance      = 57;
    inline constexpr std::uint32_t kDefense           = 58;
    inline constexpr std::uint32_t kPickPower         = 59;
    inline constexpr std::uint32_t kAttackPower       = 60;
    inline constexpr std::uint32_t kWingTicks         = 61;
    inline constexpr std::uint32_t kXp                = 62;
    inline constexpr std::uint32_t kLevel             = 63;
    inline constexpr std::uint32_t kPotionCooldown    = 64;
    inline constexpr std::uint32_t kStatusEffectsCsv  = 65;
    inline constexpr std::uint32_t kArmorSetBonus     = 66;
    // Component "container" & "item"
    inline constexpr std::uint32_t kMaxSlots          = 70;
    inline constexpr std::uint32_t kEquipSlots        = 71;
    inline constexpr std::uint32_t kSelectedSlot      = 72;
    inline constexpr std::uint32_t kCurrencyCopper    = 73;
    inline constexpr std::uint32_t kInputSeq          = 74;
    inline constexpr std::uint32_t kItemId            = 80;
    inline constexpr std::uint32_t kItemCount         = 81;
    inline constexpr std::uint32_t kItemDurability    = 82;
    inline constexpr std::uint32_t kItemPrefix        = 83;
    inline constexpr std::uint32_t kPickupTick        = 84;
    inline constexpr std::uint32_t kExpireTick        = 85;
    inline constexpr std::uint32_t kItemMeaning       = 86;
    // Component "station" & "signal"
    inline constexpr std::uint32_t kCellX             = 90;
    inline constexpr std::uint32_t kCellY             = 91;
    inline constexpr std::uint32_t kCellZ             = 92;
    inline constexpr std::uint32_t kSmeltProgress     = 93;
    inline constexpr std::uint32_t kFuelTicks         = 94;
    inline constexpr std::uint32_t kFuelMax           = 95;
    inline constexpr std::uint32_t kSignalPower       = 96;
    inline constexpr std::uint32_t kSignalNextPower   = 97;
    inline constexpr std::uint32_t kSignalLastPower   = 98;
    inline constexpr std::uint32_t kSignalGateOp      = 99;
    inline constexpr std::uint32_t kSignalTimerPeriod = 100;
    inline constexpr std::uint32_t kSignalDestX       = 101;
    inline constexpr std::uint32_t kSignalDestY       = 102;
    inline constexpr std::uint32_t kSignalDestZ       = 103;
    inline constexpr std::uint32_t kTargetWorld       = 104;
    inline constexpr std::uint32_t kActiveLongActionId= 105;
    // Component "combat" & "cognition"
    inline constexpr std::uint32_t kFaction           = 110;
    inline constexpr std::uint32_t kContactDamage     = 111;
    inline constexpr std::uint32_t kBossPhase         = 112;
    inline constexpr std::uint32_t kAiCooldown        = 113;
    inline constexpr std::uint32_t kOwnerEntity       = 114;
    inline constexpr std::uint32_t kPierce            = 115;
    inline constexpr std::uint32_t kProjGravity       = 116;
    inline constexpr std::uint32_t kHomingAccel       = 117;
    inline constexpr std::uint32_t kProjExpireTick    = 118;
    inline constexpr std::uint32_t kDriveHunger       = 120;
    inline constexpr std::uint32_t kDriveEnergy       = 121;
    inline constexpr std::uint32_t kDriveSafety       = 122;
    inline constexpr std::uint32_t kDriveSocial       = 123;
    inline constexpr std::uint32_t kTopGoal           = 124;
    inline constexpr std::uint32_t kActivePlanCsv     = 125;
    inline constexpr std::uint32_t kBeliefsJson       = 126;
    inline constexpr std::uint32_t kMemoriesJson      = 127;
    inline constexpr std::uint32_t kTrustScore        = 128;
    inline constexpr std::uint32_t kHappiness         = 129;
    inline constexpr std::uint32_t kHomeValid         = 130;
    inline constexpr std::uint32_t kControlMode       = 131;
    inline constexpr std::uint32_t kResidentPolicy    = 132;
    inline constexpr std::uint32_t kResidentState     = 133;
    // Component "chunk"
    inline constexpr std::uint32_t kChunkCx           = 140;
    inline constexpr std::uint32_t kChunkCy           = 141;
    inline constexpr std::uint32_t kChunkCz           = 142;
    inline constexpr std::uint32_t kChunkRev          = 143;
    inline constexpr std::uint32_t kChunkBlobB64      = 144;
    // Component "world" acoustic & progression metadata
    inline constexpr std::uint32_t kAudioX            = 150;
    inline constexpr std::uint32_t kAudioY            = 151;
    inline constexpr std::uint32_t kAudioZ            = 152;
    inline constexpr std::uint32_t kAudioEventSeq     = 153;
    inline constexpr std::uint32_t kAudioEventRev     = 154;
    inline constexpr std::uint32_t kMsntCommittedMask = 155;
} // namespace GenericWorldFields

namespace GenericWorldRelations {
    inline constexpr kernel::RelationTypeKey kRelContains{1001, 1};
    inline constexpr kernel::RelationTypeKey kRelEquipped{1002, 1};
    inline constexpr kernel::RelationTypeKey kRelTargets{1003, 1};
    inline constexpr kernel::RelationTypeKey kRelAnchoredTo{1004, 1};
    inline constexpr kernel::RelationTypeKey kRelSignalLink{1005, 1};
    inline constexpr kernel::RelationTypeKey kRelResidesIn{1006, 1};
    inline constexpr kernel::RelationTypeKey kRelPortalLinked{1007, 1};
    inline constexpr kernel::RelationTypeKey kRelOwnedBy{1008, 1};
    inline constexpr std::uint64_t kRoleSrc = 1;
    inline constexpr std::uint64_t kRoleDst = 2;
} // namespace GenericWorldRelations

namespace GenericWorldRuleIds {
    inline constexpr kernel::RuleId kSpatialEdit          = 4001;
    inline constexpr kernel::RuleId kJoinOrMove           = 4002;
    inline constexpr kernel::RuleId kContainerCraft       = 4003;
    inline constexpr kernel::RuleId kEconomyTrade         = 4004;
    inline constexpr kernel::RuleId kSignalInteract       = 4005;
    inline constexpr kernel::RuleId kEnvPolicyPatch       = 4006;
    inline constexpr kernel::RuleId kSocialInteract       = 4007;
    inline constexpr kernel::RuleId kCombatProjectile     = 4008;
    inline constexpr kernel::RuleId kPortalTransfer       = 4009;
    inline constexpr kernel::RuleId kTickSpatialTerrain   = 4011;
    inline constexpr kernel::RuleId kTickKinematicsVitals = 4012;
    inline constexpr kernel::RuleId kTickContainerCraft   = 4013;
    inline constexpr kernel::RuleId kTickCellularCircuit  = 4014;
    inline constexpr kernel::RuleId kTickFluidEnvironment = 4015;
    inline constexpr kernel::RuleId kTickEcologyCognition = 4016;
    inline constexpr kernel::RuleId kTickCombatPortal     = 4017;
    enum class Availability { Alive, Down, Any };
    struct CommandPort {
        const char* name{};
        const char* label{};
        const char* kind{"int"};
        std::int64_t low{1};
        std::optional<std::int64_t> high{};
        std::optional<std::int64_t> initial{};
    };
    struct DomainCommand {
        std::string_view name;
        kernel::RuleId rule;
        const char* label{};
        bool cell{};
        std::vector<CommandPort> fields{};
        Availability availability{Availability::Alive};
    };

    // Names and argument metadata belong to the spatial provider. Group
    // selectors are for dispatch only and are not individual player commands.
    [[nodiscard]] inline const std::vector<DomainCommand>& Commands() {
        static const CommandPort item{"item_id","物品编号","int",1,65535};
        static const CommandPort count{"count","数量","int",1,{},1};
        static const CommandPort channel{"channel","通道","int",0,2,0};
        static const CommandPort recipe{"recipe_id","配方标识","text"};
        static const CommandPort resident{"npc_role","角色标识","text"};
        static const std::vector<DomainCommand> commands{
            {"spatial_edit",kSpatialEdit},{"mine",kSpatialEdit,"采集",true},
            {"mine_wall",kSpatialEdit,"回收墙体",true},{"place",kSpatialEdit,"放置",true,{item}},
            {"place_wall",kSpatialEdit,"放置墙体",true,{item}},
            {"place_signal",kSpatialEdit,"放置信号",true,{channel}},{"remove_signal",kSpatialEdit,"移除信号",true,{channel}},
            {"interact",kSpatialEdit,"与地块交互",true},{"toggle",kSpatialEdit,"切换地块状态",true},
            {"ignite",kSpatialEdit,"点亮地块",true},
            {"join",kJoinOrMove},{"move",kJoinOrMove},{"join_or_move",kJoinOrMove},
            {"respawn",kJoinOrMove,"重生",false,{},Availability::Down},
            {"chat",kJoinOrMove,"说话",false,{{"text","消息","text"}},Availability::Any},
            {"consume",kJoinOrMove,"使用物品",false,{item}},
            {"craft",kContainerCraft,"按配方制作",false,{recipe}},
            {"container_craft",kContainerCraft},{"container",kContainerCraft},
            {"smelt",kContainerCraft,"按配方处理",true,{recipe}},
            {"furnace_load",kContainerCraft,"装入材料",true,{{"input_item","材料编号"},{"fuel_item","燃料编号"}}},
            {"furnace_cancel",kContainerCraft,"停止加工",true},
            {"shimmer",kContainerCraft},{"shimmer_transmute",kContainerCraft,"物品转化",false,{item}},
            {"drop",kContainerCraft,"放下物品",false,{item,count}},
            {"equip",kContainerCraft,"佩戴",false,{item}},{"unequip",kContainerCraft,"取下",false,{item}},
            {"chest_store",kContainerCraft,"存入容器",true,{item,count}},
            {"chest_take",kContainerCraft,"从容器取出",true,{item,count}},
            {"trade",kEconomyTrade},{"economy_trade",kEconomyTrade},
            {"buy",kEconomyTrade,"买入",false,{resident,item,count}},
            {"sell",kEconomyTrade,"卖出",false,{resident,item,count}},
            {"heal",kEconomyTrade,"请求照料",false,{resident}},{"reforge",kEconomyTrade,"重铸",false,{resident,item}},
            {"signal",kSignalInteract},{"signal_interact",kSignalInteract},{"wire",kSignalInteract},
            {"env_policy",kEnvPolicyPatch},{"env_policy_patch",kEnvPolicyPatch},
            {"social",kSocialInteract},{"social_interact",kSocialInteract},
            {"npc_talk",kSocialInteract,"与居民交谈",false,{resident}},
            {"combat",kCombatProjectile},{"combat_projectile",kCombatProjectile},
            {"attack",kCombatProjectile},{"summon_boss",kCombatProjectile},
            {"portal",kPortalTransfer},{"portal_transfer",kPortalTransfer},
        };
        return commands;
    }
    [[nodiscard]] inline const DomainCommand* FindCommand(std::string_view id) {
        const auto& commands=Commands();
        const auto at=std::find_if(commands.begin(),commands.end(),[&](const auto& command){return command.name==id;});
        return at==commands.end()?nullptr:&*at;
    }
    [[nodiscard]] inline kernel::RuleId Operation(std::string_view name,std::string_view payload) {
        if (name=="social" && payload=="chat") return kJoinOrMove;
        const auto* command=FindCommand(name);
        return command?command->rule:0;
    }
    [[nodiscard]] inline core::Value::Array Options(kernel::RuleId rule,bool alive) {
        core::Value::Array result;
        for (const auto& action:Commands()) {
            if (action.rule!=rule || !action.label || (action.availability==Availability::Alive && !alive) ||
                (action.availability==Availability::Down && alive)) continue;
            core::Value::Array ports;
            for (const auto& field:action.fields) {
                core::Value::Object data{{"id",core::Value(field.name)},{"label",core::Value(field.label)},
                    {"kind",core::Value(field.kind)}};
                if (std::string_view(field.kind)=="int") {
                    const auto put=[&](const char* key,std::int64_t value) {
                        data.emplace_back(key,core::Value(core::Decimal{std::to_string(value)}));
                    };
                    put("min",field.low);
                    if (field.high) put("max",*field.high);
                    if (field.initial) put("default",*field.initial);
                }
                ports.emplace_back(std::move(data));
            }
            result.emplace_back(core::Value::Object{{"op",core::Value(std::string(action.name))},
                {"title",core::Value(action.label)},{"cell",core::Value(action.cell)},{"arguments",core::Value(std::move(ports))}});
        }
        return result;
    }
    [[nodiscard]] inline bool IsScheduled(kernel::RuleId id) noexcept {
        return id>=kTickSpatialTerrain && id<=kTickCombatPortal;
    }
} // namespace GenericWorldRuleIds

struct GenericCellDef {
    std::uint16_t id{0};
    std::string key{};
    std::string name{};
    bool solid{true};
    bool transparent{false};
    bool platform{false};
    bool climbable{false};
    bool flammable{false};
    bool liquid{false};
    bool interactive{false};
    bool hazardous{false};
    std::uint8_t fluid_type{0};
    std::uint16_t hazard_damage{0};
    std::uint8_t light_r{0};
    std::uint8_t light_g{0};
    std::uint8_t light_b{0};
    std::uint16_t hardness{1};
    std::uint16_t drop_item{0};
    std::uint16_t toggle_pair_id{0};
    std::string block_entity_kind{};
    std::string color_hex{"#808080"};
};

struct GenericWallDef {
    std::uint8_t id{0};
    std::string key{};
    std::string name{};
    std::string color_hex{"#404040"};
};

struct GenericItemDef {
    std::uint16_t id{0};
    std::string key{};
    std::string name{};
    std::string category{};
    std::string meaning{};
    std::uint16_t place_cell{0};
    std::uint8_t place_wall{0};
    std::int32_t pick_power{0};
    std::int32_t attack{1};
    std::int32_t mana_cost{0};
    std::int32_t defense{0};
    std::int32_t heal_hp{0};
    std::int32_t heal_mana{0};
    std::int32_t feed_hunger{0};
    std::int32_t permanent_max_hp{0};
    std::int32_t permanent_max_mana{0};
    std::int32_t max_durability{0};
    std::int32_t price_copper{100};
    std::string accessory_effect{};
    std::string armor_set_id{};
    std::string summon_boss_key{};
    std::string status_effect{};
    std::int32_t potion_cooldown_ticks{0};
    std::uint16_t ammo_item_id{0};
    std::string icon_color{"#c0c8d8"};
};

struct GenericRecipeDef {
    std::string id{};
    std::uint16_t station_cell{0};
    std::uint16_t output_item{0};
    std::uint16_t output_count{1};
    std::vector<std::pair<std::uint16_t, std::uint16_t>> inputs{};
};

struct GenericSmeltDef {
    std::string id{};
    std::uint16_t input_item{0};
    std::uint16_t output_item{0};
    std::uint16_t output_count{1};
    std::int32_t cook_ticks{10};
};

struct GenericFuelDef {
    std::uint16_t item_id{0};
    std::int32_t burn_ticks{20};
};

struct GenericPrefixDef {
    std::string id{};
    std::string name{};
    double damage_mult{1.0};
    std::int32_t defense_bonus{0};
    std::int32_t pick_bonus{0};
    std::int32_t reforge_cost_copper{500};
};

struct GenericFluidReactionDef {
    std::uint8_t fluid_a{0};
    std::uint8_t fluid_b{0};
    std::uint16_t product_cell{0};
};

struct GenericTransmuteDef {
    std::uint16_t input_item{0};
    std::uint16_t output_item{0};
    std::uint16_t output_count{1};
};

struct GenericDefeatDrop {
    std::string class_tag{};
    std::uint16_t item_id{};
    std::uint16_t count{1};
};

struct GenericBossDef {
    std::string key{};
    std::string name{};
    double max_hp{300.0};
    double contact_damage{18.0};
    double half_x{0.9};
    double half_y{1.4};
    double half_z{0.9};
    std::uint16_t reward_item{0};
    std::uint16_t reward_count{1};
    bool triggers_awakened_mode{false};
    std::uint16_t awakened_seed_ore_cell{0};
    std::uint32_t msnt_node_id{0};
};

struct GenericNpcArchetypeDef {
    std::string role{};
    std::string name{};
    std::string preferred_biome{};
    std::vector<std::pair<std::uint16_t, std::int32_t>> shop_items{};
    std::vector<std::pair<std::uint16_t, std::int32_t>> awakened_shop_items{};
};

struct GenericStarterItemDef {
    std::uint16_t item_id{0};
    std::uint16_t count{1};
    std::int32_t durability{0};
    std::string prefix{};
};

struct GenericStructureCellDef {
    std::int32_t dx{0};
    std::int32_t dy{0};
    std::int32_t dz{0};
    std::uint16_t fg_cell{0};
    std::uint8_t wall{0};
    std::uint8_t fluid_type{0};
    std::uint8_t fluid_level{0};
    std::uint8_t light_level{0};
    bool clear_cell{false};
};

struct GenericStructureTemplateDef {
    std::string id{};
    std::string shape{"box_room"};
    std::string anchor_mode{"fixed_surface"};
    std::int32_t anchor_x{0};
    std::int32_t anchor_y{0};
    std::int32_t anchor_z{0};
    std::int32_t anchor_x_num{1};
    std::int32_t anchor_x_den{2};
    std::int32_t anchor_y_num{1};
    std::int32_t anchor_y_den{2};
    std::string alt_seed_text{};
    std::int32_t alt_anchor_x_num{1};
    std::int32_t alt_anchor_x_den{2};
    std::int32_t min_dx{0}, max_dx{0};
    std::int32_t min_dy{0}, max_dy{0};
    std::int32_t min_dz{0}, max_dz{0};
    std::int32_t exclude_trees_pad{0};
    std::uint8_t interior_wall{0};
    bool fill_wall_edges{false};
    std::uint16_t floor_cell{0};
    std::uint16_t ceiling_cell{0};
    std::uint16_t wall_cell{0};
    std::uint16_t roof_edge_cell{0};
    std::uint16_t window_cell{0};
    std::int32_t window_dy{0};
    std::uint16_t surface_cell{0};
    std::uint16_t subsurface_cell{0};
    std::uint16_t deep_cell{0};
    std::uint8_t fill_fluid_type{0};
    std::uint8_t fill_fluid_level{0};
    std::int32_t fill_fluid_min_dy{0};
    std::uint8_t fill_fluid_light{0};
    std::vector<GenericStructureCellDef> cells{};
};

struct GenericStratumDef {
    std::string id{};
    std::int32_t start_y_from_bottom_div{5};
    std::int32_t floor_band_depth{10};
    std::int32_t lava_top_from_bottom{6};
    std::int32_t lava_bottom_from_bottom{4};
    std::int32_t bridge_y_from_bottom{8};
    std::int32_t bridge_half_span{40};
    std::int32_t bridge_step{4};
    std::uint16_t bridge_cell{0};
    std::uint8_t wall_id{0};
    std::uint16_t filler_cell{0};
    std::uint16_t ore_cell{0};
    std::uint32_t ore_floor_mod{12};
    std::uint32_t ore_cave_mod{14};
    std::int32_t altar_dy{2};
    std::uint16_t altar_cell{0};
    std::uint8_t altar_light{10};
    std::uint8_t fluid_type{2};
    std::uint8_t fluid_level{200};
    std::uint8_t fluid_light{14};
};

struct GenericBiomeDef {
    std::string id{};
    double min_x_frac{0.0};
    double max_x_frac{1.0};
    double elev_min{0.0};
    double temp_min{0.0};
    double temp_max{1.0};
    double moist_min{0.0};
    double moist_max{1.0};
    double height_offset{0.0};
    std::uint16_t surface_cell{1};
    std::uint16_t subsurface_cell{2};
    std::uint16_t deep_subsurface_cell{0};
    std::uint16_t stone_cell{3};
    std::uint16_t rare_surface_cell{0};
    std::uint32_t rare_surface_mod{0};
    std::uint8_t wall_id{1};
    std::uint8_t deep_wall_id{2};
    std::uint32_t tree_chance_mod{0};
    std::uint16_t tree_trunk_cell{0};
    std::uint16_t tree_alt_trunk_cell{0};
    std::uint16_t tree_leaves_cell{0};
    std::uint16_t flora_primary_cell{0};
    std::uint16_t flora_secondary_cell{0};
    std::uint16_t flora_grass_cell{0};
    std::uint8_t cave_fluid_type{0};
    std::uint8_t cave_fluid_level{0};
    std::uint32_t cave_fluid_mod{0};
    bool freeze_sea_surface{false};
};

struct GenericOreVeinDef {
    std::uint16_t cell_id{0};
    std::int32_t min_y{0};
    std::int32_t max_y{96};
    double min_y_frac{0.0};
    double max_y_frac{1.0};
    std::uint32_t chance_per_1000{10};
    std::uint8_t light_level{0};
};

struct GenericSeedModifierDef {
    std::string seed_text{};
    std::string force_biome{};
    double force_biome_min_x_frac{0.0};
    double cave_threshold_override{0.0};
};

struct GenericArmorSetDef {
    std::string set_id{};
    std::int32_t bonus_defense{0};
    double bonus_damage_mult{1.0};
    double bonus_speed_mult{1.0};
};

struct GenericMsntMilestoneDef {
    std::uint32_t node_id{1};
    std::uint32_t parent_node_id{0xFFFFFFFFu};
    std::string key{};
    std::string trigger_boss_key{};
    std::uint64_t fact_bit{1};
};

struct GenericContentCatalog {
    std::string catalog_id{};
    std::string display_name{};
    std::map<std::string, std::set<std::string>> entity_components{};
    std::string renderer_kind{"webgl2_voxel"}; // "webgl2_voxel" | "canvas2d_tile" | "generic_actor_view"
    std::int32_t dimensions{0};               // 0, 2, or 3
    std::int32_t chunk_sx{16};
    std::int32_t chunk_sy{96};
    std::int32_t chunk_sz{16};
    std::int32_t default_width{320};
    std::int32_t default_height{160};
    std::int32_t sea_level{36};
    std::string generator_profile{"flat_grid"};
    // Terrain material key bindings (resolved purely from package JSON)
    std::uint16_t bedrock_cell{0};
    std::uint16_t default_stone_cell{0};
    std::uint16_t beach_primary_cell{0};
    std::uint16_t beach_secondary_cell{0};
    std::uint16_t ice_cell{0};
    std::uint16_t lamp_off_cell{0};
    std::uint16_t lamp_on_cell{0};
    std::uint16_t wire_cell{0};
    std::uint16_t fire_cell{0};
    std::uint16_t water_cell{0};
    std::uint16_t lava_cell{0};
    std::uint16_t tnt_cell{0};
    std::uint16_t flint_item{0};
    std::uint16_t furnace_cell{0};
    std::uint16_t furnace_lit_cell{0};
    std::uint16_t actuator_solid_cell{0};
    std::uint16_t actuator_open_cell{0};
    std::uint16_t cavern_bonus_cell{0};
    std::uint32_t cavern_bonus_mod{0};
    std::uint8_t cavern_bonus_light{0};
    double cave_threshold{0.65};
    std::int32_t cave_lava_max_y{10};
    bool enclosure_housing_enabled{false};
    bool multi_channel_wires_enabled{false};
    bool hunger_enabled{false};
    bool mana_enabled{false};

    std::vector<GenericCellDef> cells{};
    std::vector<GenericWallDef> walls{};
    std::vector<GenericItemDef> items{};
    std::vector<GenericRecipeDef> recipes{};
    std::vector<GenericSmeltDef> smelt_recipes{};
    std::vector<GenericFuelDef> fuels{};
    std::vector<GenericPrefixDef> prefixes{};
    std::vector<GenericFluidReactionDef> fluid_reactions{};
    std::vector<GenericTransmuteDef> shimmer_transmutations{};
    std::vector<GenericBossDef> bosses{};
    std::vector<GenericDefeatDrop> defeat_drops{};
    std::int32_t simulation_distance{};
    std::vector<GenericNpcArchetypeDef> npc_archetypes{};
    std::vector<GenericStarterItemDef> starter_kit{};
    std::vector<GenericStructureTemplateDef> structure_templates{};
    std::vector<GenericStratumDef> stratum_bands{};
    std::vector<GenericBiomeDef> biomes{};
    std::vector<GenericOreVeinDef> ores{};
    std::vector<GenericSeedModifierDef> seed_modifiers{};
    std::vector<GenericArmorSetDef> armor_sets{};
    std::vector<GenericMsntMilestoneDef> msnt_milestones{};
    std::vector<std::string> fauna_kinds{};
    std::vector<std::string> hostile_kinds{};
    core::Value hud_schema{};
    core::Value controls_schema{};
    core::Value audio_cues{};
    core::Value portal_targets{};

    [[nodiscard]] const GenericCellDef* FindCell(std::uint16_t id) const noexcept;
    [[nodiscard]] const GenericCellDef* FindCellByKey(std::string_view k) const noexcept;
    [[nodiscard]] const GenericItemDef* FindItem(std::uint16_t id) const noexcept;
    [[nodiscard]] const GenericItemDef* FindItemByKey(std::string_view k) const noexcept;
    [[nodiscard]] const GenericItemDef* FindItemByMeaning(std::string_view m) const noexcept;
    [[nodiscard]] const GenericRecipeDef* FindRecipe(std::string_view rid) const noexcept;
    [[nodiscard]] const GenericSmeltDef* FindSmeltByInput(std::uint16_t input_item) const noexcept;
    [[nodiscard]] const GenericFuelDef* FindFuel(std::uint16_t item_id) const noexcept;
    [[nodiscard]] const GenericBossDef* FindBoss(std::string_view bkey) const noexcept;
    [[nodiscard]] const GenericPrefixDef* FindPrefix(std::string_view pid) const noexcept;
    [[nodiscard]] const GenericArmorSetDef* FindArmorSet(std::string_view sid) const noexcept;

    [[nodiscard]] core::Value ToValue() const;
    [[nodiscard]] static bool FromValue(const core::Value& v, GenericContentCatalog& out);
};

struct GenericCellSample {
    std::uint16_t fg_cell{0};
    std::uint8_t wall{0};
    std::uint8_t fluid_type{0};
    std::uint8_t fluid_level{0};
    std::uint8_t light_level{0};
};

class GenericTerrainGenerator {
public:
    GenericTerrainGenerator(
        GenericContentCatalog catalog,
        std::string seed_text,
        std::uint64_t seed_u64,
        std::int32_t world_w = 0,
        std::int32_t world_h = 0
    ) noexcept;

    [[nodiscard]] bool Is3D() const noexcept { return cat_.dimensions == 3; }
    [[nodiscard]] std::int32_t Dimensions() const noexcept { return cat_.dimensions; }
    [[nodiscard]] std::uint64_t Seed() const noexcept { return seed_; }
    [[nodiscard]] const std::string& SeedText() const noexcept { return seed_text_; }
    [[nodiscard]] std::int32_t Width() const noexcept { return world_w_; }
    [[nodiscard]] std::int32_t Height() const noexcept { return world_h_; }
    [[nodiscard]] const GenericContentCatalog& Catalog() const noexcept { return cat_; }

    [[nodiscard]] std::string BiomeAt3D(std::int32_t wx, std::int32_t wz) const noexcept;
    [[nodiscard]] std::int32_t SurfaceHeight3D(std::int32_t wx, std::int32_t wz) const noexcept;
    [[nodiscard]] std::string BiomeAt2D(std::int32_t x) const noexcept;
    [[nodiscard]] std::array<std::int32_t, 3> StructureAnchor(const GenericStructureTemplateDef& structure) const noexcept;
    [[nodiscard]] std::int32_t SurfaceY2D(std::int32_t x) const noexcept;
    [[nodiscard]] std::uint16_t SampleLight(const GenericCellSample& sample) const noexcept;
    [[nodiscard]] GenericCellSample SampleAt(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept;
    [[nodiscard]] std::string ComputeSeedDigest(std::int32_t radius_or_step = 1) const;
    void PopulatePartition(driver::SpatialPartitionCoord3D coord, driver::SpatialPartitionRecord& rec,
                           std::int32_t sx, std::int32_t sy, std::int32_t sz) const;

private:
    struct TerrainColumn {
        const GenericBiomeDef* biome;
        std::int32_t surface;
        const GenericBiomeDef* tree_biome;
        std::int32_t tree_surface;
    };
    [[nodiscard]] GenericCellSample SampleCell(std::int32_t x, std::int32_t y, std::int32_t z, const TerrainColumn* column) const noexcept;
    [[nodiscard]] std::int32_t SurfaceForBiome(std::int32_t x, std::int32_t z, const GenericBiomeDef* biome) const noexcept;
    const GenericBiomeDef* SelectBiome3D(std::int32_t wx, std::int32_t wz) const noexcept;
    const GenericBiomeDef* SelectBiome2D(std::int32_t x) const noexcept;
    bool EvaluateStructure3D(std::int32_t wx, std::int32_t wy, std::int32_t wz, GenericCellSample& out) const noexcept;
    bool EvaluateStructure2D(std::int32_t x, std::int32_t y,
                             bool above_surface_only, GenericCellSample& out) const noexcept;
    bool EvaluateStratum2D(std::int32_t x, std::int32_t y, std::int32_t spawn_x, GenericCellSample& out) const noexcept;
    bool IsExcludedFromTrees3D(std::int32_t tx, std::int32_t tz) const noexcept;

    GenericContentCatalog cat_;
    std::string seed_text_;
    std::uint64_t seed_{20261127ULL};
    std::int32_t world_w_{320};
    std::int32_t world_h_{160};
};

[[nodiscard]] const kernel::SnapshotEntityFilter& InactiveProjectileFilter();

class GenericSpatialProjectionAdapter final : public IWorldSpatialProjectionAdapter {
public:
    GenericSpatialProjectionAdapter(
        std::shared_ptr<const GenericContentCatalog> catalog,
        std::shared_ptr<const GenericTerrainGenerator> generator
    );

    [[nodiscard]] bool IsSpatial() const noexcept override { return cat_ && cat_->dimensions > 0; }
    [[nodiscard]] std::int32_t Dimensions() const noexcept override { return cat_ ? cat_->dimensions : 0; }
    [[nodiscard]] std::array<std::int32_t, 3> PartitionSize() const noexcept override;
    [[nodiscard]] std::array<std::int32_t, 3> PartitionCoordForPos(double x, double y, double z) const noexcept override;
    void SyncFromSnapshot(const worldloom::kernel::WorldSnapshot& snap) override;
    [[nodiscard]] SpatialCellQueryResult QueryCell(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept override;
    [[nodiscard]] std::uint64_t PartitionRevisionIfLoaded(
        std::int32_t cx, std::int32_t cy, std::int32_t cz
    ) const noexcept override;
    // A mutable field handle disables whole-view reuse. The second value changes on a content reset.
    [[nodiscard]] std::pair<std::uint64_t, std::uint64_t> PartitionChangeVersions() const noexcept override {
        std::lock_guard lock(mutex_);
        return {partition_changes_, last_partition_reset_};
    }
    [[nodiscard]] bool CopySyncedPartition(driver::SpatialPartitionCoord3D coord, std::int64_t revision,
                                           std::string_view encoded, driver::SpatialPartitionRecord& out) const;
    [[nodiscard]] bool ExportPartitionWlc4(
        std::int32_t cx, std::int32_t cy, std::int32_t cz,
        std::uint64_t& out_part_rev,
        std::uint8_t& out_layer_mask,
        std::array<std::vector<core::u8>, 4>& out_layers
    ) const override;
    [[nodiscard]] core::Value BuildManifestJson(
        std::string_view world_key,
        const worldloom::kernel::WorldSnapshot& snap
    ) const override;
    [[nodiscard]] std::vector<ProjectedAudioEvent> DrainAudioEventsAfter(
        std::uint64_t after_event_id
    ) const override;

    void PushAudioEvent(ProjectedAudioEvent ev);
    [[nodiscard]] driver::PartitionedSpatialField& MutableField() noexcept {
        std::lock_guard lock(mutex_);
        partition_changes_ = 0;
        return field_;
    }
    [[nodiscard]] const driver::PartitionedSpatialField& Field() const noexcept { return field_; }
    [[nodiscard]] const GenericContentCatalog& Catalog() const noexcept { return *cat_; }
    [[nodiscard]] const GenericTerrainGenerator& Generator() const noexcept { return *gen_; }

private:
    std::shared_ptr<const GenericContentCatalog> cat_;
    std::shared_ptr<const GenericTerrainGenerator> gen_;
    mutable std::mutex mutex_;
    driver::PartitionedSpatialField field_;
    struct CachedPartitionWlc4 {
        std::uint64_t revision{0};
        std::uint8_t layer_mask{0};
        std::array<std::vector<core::u8>, 4> layers{};
    };
    mutable std::unordered_map<std::uint64_t, CachedPartitionWlc4> wlc4_cache_;
    struct SyncedChunk {
        std::int64_t revision;
        std::string encoded;
    };
    std::unordered_map<std::uint64_t, SyncedChunk> synced_chunks_;
    std::uint64_t partition_changes_{1};
    std::uint64_t last_partition_reset_{};
    std::array<ProjectedAudioEvent, 256> audio_ring_{};
    std::uint64_t audio_write_seq_{0};
};

struct GenericWorldSharedState final:PackageContext {
    std::shared_ptr<const GenericContentCatalog> catalog;
    std::shared_ptr<const GenericTerrainGenerator> generator;
    std::shared_ptr<GenericSpatialProjectionAdapter> grid;
    sensory::HysteresisTracker hysteresis_tracker;
    narrative::MSNTTreeContainer<256> msnt_tree;
    std::map<core::u64, narrative::EpistemicBeliefStore> npc_beliefs;
    std::map<core::u64, narrative::DynamicAgentMemoryStore> npc_memories;
    std::vector<std::string> enabled_driver_capabilities;
    bool creative_on_first_join{false};
    std::vector<std::array<std::int32_t, 4>> generated_block_entities;
    std::int64_t synced_msnt_mask{0};
    std::mutex mutex;
};

[[nodiscard]] kernel::RelationOptions BuildGenericWorldRelationOptions(
    std::string source_id = "worldloom.generic.relations"
);

[[nodiscard]] std::vector<NativeFieldBinding> BuildGenericWorldFieldBindings();

[[nodiscard]] std::shared_ptr<GenericWorldSharedState> CreateGenericWorldSharedState(
    GenericContentCatalog catalog,
    std::string seed_text,
    std::int32_t world_w = 0,
    std::int32_t world_h = 0,
    std::span<const std::string> driver_capabilities = {}
);

[[nodiscard]] std::vector<std::shared_ptr<const NativeModelProvider>> CreateProviders(
    const std::shared_ptr<GenericWorldSharedState>& shared,
    std::span<const std::string> requested_capabilities = {}
);

struct Content final:PackageContent {
    GenericContentCatalog catalog;
    bool Instantiate(const LoadedWorldPackage&,const core::Value&,PackageAssembly&,std::string&) const override;
};

inline const GenericContentCatalog* Catalog(const LoadedWorldPackage& package) {
    const auto* content=dynamic_cast<const Content*>(package.content.get());
    return content?&content->catalog:nullptr;
}

inline GenericWorldSharedState* Context(const std::shared_ptr<PackageContext>& state) {
    return dynamic_cast<GenericWorldSharedState*>(state.get());
}

} // namespace worldloom::package::construction
