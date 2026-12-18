#include "construction.hpp"
#include "catalog_numbers.hpp"
#include <worldloom/core/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>

namespace worldloom::package::construction {

namespace {

[[nodiscard]] core::Value JsonIntVal(std::int64_t v) {
    std::string norm;
    (void)core::NormalizeNumber(std::to_string(v), norm);
    return core::Value(core::Decimal{std::move(norm)});
}

[[nodiscard]] core::Value JsonUIntVal(std::uint64_t v) {
    std::string norm;
    (void)core::NormalizeNumber(std::to_string(v), norm);
    return core::Value(core::Decimal{std::move(norm)});
}

[[nodiscard]] core::Value JsonRealVal(double v) {
    if (!std::isfinite(v)) v = 0.0;
    char buf[64]{};
    const auto conv = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 4);
    if (conv.ec != std::errc{}) return JsonIntVal(0);
    std::string norm;
    if (core::NormalizeNumber(std::string_view(buf, static_cast<std::size_t>(conv.ptr - buf)), norm) !=
        core::ValueError::NONE) {
        return JsonIntVal(0);
    }
    return core::Value(core::Decimal{std::move(norm)});
}

using numbers::ValToI64;
using numbers::ReadI64;

[[nodiscard]] std::optional<double> ValToF64(const core::Value& val) {
    if (const auto* s = std::get_if<std::string>(&val.data)) {
        double out = 0.0;
        const auto res = std::from_chars(s->data(), s->data() + s->size(), out, std::chars_format::general);
        return (res.ec == std::errc{} && res.ptr == s->data() + s->size() && std::isfinite(out))
            ? std::optional<double>(out) : std::nullopt;
    }
    const auto* dec = std::get_if<core::Decimal>(&val.data);
    if (!dec) return std::nullopt;
    double out = 0.0;
    const auto res = std::from_chars(dec->text.data(), dec->text.data() + dec->text.size(), out, std::chars_format::general);
    return (res.ec == std::errc{} && res.ptr == dec->text.data() + dec->text.size() && std::isfinite(out))
        ? std::optional<double>(out) : std::nullopt;
}

[[nodiscard]] double ReadF64(const core::Value& obj, std::string_view key, double def = 0.0) {
    const auto* m = core::Member(obj, key);
    if (!m) return def;
    return ValToF64(*m).value_or(def);
}

[[nodiscard]] bool ReadBoolDef(const core::Value& obj, std::string_view key, bool def = false) {
    const auto* m = core::Member(obj, key);
    if (!m) return def;
    if (const auto* b = std::get_if<bool>(&m->data)) return *b;
    return def;
}

[[nodiscard]] std::string ReadStrDef(const core::Value& obj, std::string_view key, std::string def = {}) {
    const auto* m = core::Member(obj, key);
    if (!m) return def;
    if (const auto* s = std::get_if<std::string>(&m->data)) return *s;
    return def;
}

} // namespace

const GenericCellDef* GenericContentCatalog::FindCell(std::uint16_t id) const noexcept {
    if (id < cells.size() && cells[id].id == id) return &cells[id];
    for (const auto& c : cells) if (c.id == id) return &c;
    return nullptr;
}

const GenericCellDef* GenericContentCatalog::FindCellByKey(std::string_view k) const noexcept {
    for (const auto& c : cells) if (c.key == k) return &c;
    return nullptr;
}

const GenericItemDef* GenericContentCatalog::FindItem(std::uint16_t id) const noexcept {
    if (id < items.size() && items[id].id == id) return &items[id];
    for (const auto& it : items) if (it.id == id) return &it;
    return nullptr;
}

const GenericItemDef* GenericContentCatalog::FindItemByKey(std::string_view k) const noexcept {
    for (const auto& it : items) if (it.key == k) return &it;
    return nullptr;
}

const GenericItemDef* GenericContentCatalog::FindItemByMeaning(std::string_view m) const noexcept {
    if (m.empty()) return nullptr;
    for (const auto& it : items) if (it.meaning == m) return &it;
    return nullptr;
}

const GenericRecipeDef* GenericContentCatalog::FindRecipe(std::string_view rid) const noexcept {
    for (const auto& r : recipes) if (r.id == rid) return &r;
    return nullptr;
}

const GenericSmeltDef* GenericContentCatalog::FindSmeltByInput(std::uint16_t input_item) const noexcept {
    for (const auto& s : smelt_recipes) if (s.input_item == input_item) return &s;
    return nullptr;
}

const GenericFuelDef* GenericContentCatalog::FindFuel(std::uint16_t item_id) const noexcept {
    for (const auto& f : fuels) if (f.item_id == item_id) return &f;
    return nullptr;
}

const GenericBossDef* GenericContentCatalog::FindBoss(std::string_view bkey) const noexcept {
    for (const auto& b : bosses) if (b.key == bkey) return &b;
    return nullptr;
}

const GenericPrefixDef* GenericContentCatalog::FindPrefix(std::string_view pid) const noexcept {
    for (const auto& p : prefixes) if (p.id == pid) return &p;
    return nullptr;
}

const GenericArmorSetDef* GenericContentCatalog::FindArmorSet(std::string_view sid) const noexcept {
    if (sid.empty()) return nullptr;
    for (const auto& a : armor_sets) if (a.set_id == sid) return &a;
    return nullptr;
}

core::Value GenericContentCatalog::ToValue() const {
    using core::Value;
    Value::Array cells_a, walls_a, items_a, recipes_a, smelt_a, fuels_a, pref_a, fr_a, tr_a;
    Value::Array boss_a, npc_a, kit_a, struct_a, strata_a, bio_a, ore_a, smod_a, aset_a, msnt_a, fauna_a, host_a;

    for (const auto& c : cells) {
        cells_a.emplace_back(Value::Object{
            {"id", JsonUIntVal(c.id)}, {"key", Value(c.key)}, {"name", Value(c.name)},
            {"solid", Value(c.solid)}, {"transparent", Value(c.transparent)},
            {"platform", Value(c.platform)}, {"climbable", Value(c.climbable)},
            {"flammable", Value(c.flammable)}, {"liquid", Value(c.liquid)},
            {"interactive", Value(c.interactive)}, {"hazardous", Value(c.hazardous)},
            {"fluid_type", JsonUIntVal(c.fluid_type)}, {"hazard_damage", JsonUIntVal(c.hazard_damage)},
            {"light_r", JsonUIntVal(c.light_r)}, {"light_g", JsonUIntVal(c.light_g)}, {"light_b", JsonUIntVal(c.light_b)},
            {"hardness", JsonUIntVal(c.hardness)}, {"drop_item", JsonUIntVal(c.drop_item)},
            {"toggle_pair_id", JsonUIntVal(c.toggle_pair_id)},
            {"block_entity_kind", Value(c.block_entity_kind)}, {"color_hex", Value(c.color_hex)},
        });
    }
    for (const auto& w : walls) {
        walls_a.emplace_back(Value::Object{
            {"id", JsonUIntVal(w.id)}, {"key", Value(w.key)}, {"name", Value(w.name)}, {"color_hex", Value(w.color_hex)},
        });
    }
    for (const auto& it : items) {
        items_a.emplace_back(Value::Object{
            {"id", JsonUIntVal(it.id)}, {"key", Value(it.key)}, {"name", Value(it.name)},
            {"category", Value(it.category)}, {"meaning", Value(it.meaning)},
            {"place_cell", JsonUIntVal(it.place_cell)}, {"place_wall", JsonUIntVal(it.place_wall)},
            {"pick_power", JsonIntVal(it.pick_power)}, {"attack", JsonIntVal(it.attack)},
            {"mana_cost", JsonIntVal(it.mana_cost)}, {"defense", JsonIntVal(it.defense)},
            {"heal_hp", JsonIntVal(it.heal_hp)}, {"heal_mana", JsonIntVal(it.heal_mana)},
            {"feed_hunger", JsonIntVal(it.feed_hunger)},
            {"permanent_max_hp", JsonIntVal(it.permanent_max_hp)},
            {"permanent_max_mana", JsonIntVal(it.permanent_max_mana)},
            {"max_durability", JsonIntVal(it.max_durability)},
            {"price_copper", JsonIntVal(it.price_copper)},
            {"accessory_effect", Value(it.accessory_effect)},
            {"armor_set_id", Value(it.armor_set_id)},
            {"summon_boss_key", Value(it.summon_boss_key)},
            {"status_effect", Value(it.status_effect)},
            {"potion_cooldown_ticks", JsonIntVal(it.potion_cooldown_ticks)},
            {"ammo_item_id", JsonUIntVal(it.ammo_item_id)},
            {"icon_color", Value(it.icon_color)},
        });
    }
    for (const auto& r : recipes) {
        Value::Array ins;
        for (const auto& [iid, cnt] : r.inputs) {
            ins.emplace_back(Value::Object{{"item", JsonUIntVal(iid)}, {"count", JsonUIntVal(cnt)}});
        }
        recipes_a.emplace_back(Value::Object{
            {"id", Value(r.id)}, {"station_cell", JsonUIntVal(r.station_cell)},
            {"output_item", JsonUIntVal(r.output_item)}, {"output_count", JsonUIntVal(r.output_count)},
            {"inputs", Value(std::move(ins))},
        });
    }
    for (const auto& s : smelt_recipes) {
        smelt_a.emplace_back(Value::Object{
            {"id", Value(s.id)}, {"input_item", JsonUIntVal(s.input_item)},
            {"output_item", JsonUIntVal(s.output_item)}, {"output_count", JsonUIntVal(s.output_count)},
            {"cook_ticks", JsonIntVal(s.cook_ticks)},
        });
    }
    for (const auto& f : fuels) {
        fuels_a.emplace_back(Value::Object{{"item_id", JsonUIntVal(f.item_id)}, {"burn_ticks", JsonIntVal(f.burn_ticks)}});
    }
    for (const auto& p : prefixes) {
        pref_a.emplace_back(Value::Object{
            {"id", Value(p.id)}, {"name", Value(p.name)}, {"damage_mult", JsonRealVal(p.damage_mult)},
            {"defense_bonus", JsonIntVal(p.defense_bonus)}, {"pick_bonus", JsonIntVal(p.pick_bonus)},
            {"reforge_cost_copper", JsonIntVal(p.reforge_cost_copper)},
        });
    }
    for (const auto& fr : fluid_reactions) {
        fr_a.emplace_back(Value::Object{
            {"fluid_a", JsonUIntVal(fr.fluid_a)}, {"fluid_b", JsonUIntVal(fr.fluid_b)},
            {"product_cell", JsonUIntVal(fr.product_cell)},
        });
    }
    for (const auto& tr : shimmer_transmutations) {
        tr_a.emplace_back(Value::Object{
            {"input_item", JsonUIntVal(tr.input_item)}, {"output_item", JsonUIntVal(tr.output_item)},
            {"output_count", JsonUIntVal(tr.output_count)},
        });
    }
    for (const auto& b : bosses) {
        boss_a.emplace_back(Value::Object{
            {"key", Value(b.key)}, {"name", Value(b.name)}, {"max_hp", JsonRealVal(b.max_hp)},
            {"contact_damage", JsonRealVal(b.contact_damage)},
            {"half_x", JsonRealVal(b.half_x)}, {"half_y", JsonRealVal(b.half_y)}, {"half_z", JsonRealVal(b.half_z)},
            {"reward_item", JsonUIntVal(b.reward_item)}, {"reward_count", JsonUIntVal(b.reward_count)},
            {"triggers_awakened_mode", Value(b.triggers_awakened_mode)},
            {"awakened_seed_ore_cell", JsonUIntVal(b.awakened_seed_ore_cell)},
            {"msnt_node_id", JsonUIntVal(b.msnt_node_id)},
        });
    }
    for (const auto& n : npc_archetypes) {
        Value::Array shop, aw_shop;
        for (const auto& [iid, pr] : n.shop_items) {
            shop.emplace_back(Value::Object{{"item_id", JsonUIntVal(iid)}, {"price_copper", JsonIntVal(pr)}});
        }
        for (const auto& [iid, pr] : n.awakened_shop_items) {
            aw_shop.emplace_back(Value::Object{{"item_id", JsonUIntVal(iid)}, {"price_copper", JsonIntVal(pr)}});
        }
        npc_a.emplace_back(Value::Object{
            {"role", Value(n.role)}, {"name", Value(n.name)}, {"preferred_biome", Value(n.preferred_biome)},
            {"shop_items", Value(std::move(shop))}, {"awakened_shop_items", Value(std::move(aw_shop))},
        });
    }
    for (const auto& k : starter_kit) {
        kit_a.emplace_back(Value::Object{
            {"item_id", JsonUIntVal(k.item_id)}, {"count", JsonUIntVal(k.count)},
            {"durability", JsonIntVal(k.durability)}, {"prefix", Value(k.prefix)},
        });
    }
    for (const auto& st : structure_templates) {
        Value::Array sc_a;
        for (const auto& sc : st.cells) {
            sc_a.emplace_back(Value::Object{
                {"dx", JsonIntVal(sc.dx)}, {"dy", JsonIntVal(sc.dy)}, {"dz", JsonIntVal(sc.dz)},
                {"fg_cell", JsonUIntVal(sc.fg_cell)}, {"wall", JsonUIntVal(sc.wall)},
                {"fluid_type", JsonUIntVal(sc.fluid_type)}, {"fluid_level", JsonUIntVal(sc.fluid_level)},
                {"light_level", JsonUIntVal(sc.light_level)}, {"clear_cell", Value(sc.clear_cell)},
            });
        }
        struct_a.emplace_back(Value::Object{
            {"id", Value(st.id)}, {"shape", Value(st.shape)}, {"anchor_mode", Value(st.anchor_mode)},
            {"anchor_x", JsonIntVal(st.anchor_x)}, {"anchor_y", JsonIntVal(st.anchor_y)}, {"anchor_z", JsonIntVal(st.anchor_z)},
            {"anchor_x_num", JsonIntVal(st.anchor_x_num)}, {"anchor_x_den", JsonIntVal(st.anchor_x_den)},
            {"anchor_y_num", JsonIntVal(st.anchor_y_num)}, {"anchor_y_den", JsonIntVal(st.anchor_y_den)},
            {"alt_seed_text", Value(st.alt_seed_text)},
            {"alt_anchor_x_num", JsonIntVal(st.alt_anchor_x_num)}, {"alt_anchor_x_den", JsonIntVal(st.alt_anchor_x_den)},
            {"min_dx", JsonIntVal(st.min_dx)}, {"max_dx", JsonIntVal(st.max_dx)},
            {"min_dy", JsonIntVal(st.min_dy)}, {"max_dy", JsonIntVal(st.max_dy)},
            {"min_dz", JsonIntVal(st.min_dz)}, {"max_dz", JsonIntVal(st.max_dz)},
            {"exclude_trees_pad", JsonIntVal(st.exclude_trees_pad)},
            {"interior_wall", JsonUIntVal(st.interior_wall)}, {"fill_wall_edges", Value(st.fill_wall_edges)},
            {"floor_cell", JsonUIntVal(st.floor_cell)}, {"ceiling_cell", JsonUIntVal(st.ceiling_cell)},
            {"wall_cell", JsonUIntVal(st.wall_cell)}, {"roof_edge_cell", JsonUIntVal(st.roof_edge_cell)},
            {"window_cell", JsonUIntVal(st.window_cell)}, {"window_dy", JsonIntVal(st.window_dy)},
            {"surface_cell", JsonUIntVal(st.surface_cell)}, {"subsurface_cell", JsonUIntVal(st.subsurface_cell)},
            {"deep_cell", JsonUIntVal(st.deep_cell)},
            {"fill_fluid_type", JsonUIntVal(st.fill_fluid_type)}, {"fill_fluid_level", JsonUIntVal(st.fill_fluid_level)},
            {"fill_fluid_min_dy", JsonIntVal(st.fill_fluid_min_dy)}, {"fill_fluid_light", JsonUIntVal(st.fill_fluid_light)},
            {"cells", Value(std::move(sc_a))},
        });
    }
    for (const auto& sb : stratum_bands) {
        strata_a.emplace_back(Value::Object{
            {"id", Value(sb.id)}, {"start_y_from_bottom_div", JsonIntVal(sb.start_y_from_bottom_div)},
            {"floor_band_depth", JsonIntVal(sb.floor_band_depth)},
            {"lava_top_from_bottom", JsonIntVal(sb.lava_top_from_bottom)},
            {"lava_bottom_from_bottom", JsonIntVal(sb.lava_bottom_from_bottom)},
            {"bridge_y_from_bottom", JsonIntVal(sb.bridge_y_from_bottom)},
            {"bridge_half_span", JsonIntVal(sb.bridge_half_span)}, {"bridge_step", JsonIntVal(sb.bridge_step)},
            {"bridge_cell", JsonUIntVal(sb.bridge_cell)}, {"wall_id", JsonUIntVal(sb.wall_id)},
            {"filler_cell", JsonUIntVal(sb.filler_cell)}, {"ore_cell", JsonUIntVal(sb.ore_cell)},
            {"ore_floor_mod", JsonUIntVal(sb.ore_floor_mod)}, {"ore_cave_mod", JsonUIntVal(sb.ore_cave_mod)},
            {"altar_dy", JsonIntVal(sb.altar_dy)}, {"altar_cell", JsonUIntVal(sb.altar_cell)},
            {"altar_light", JsonUIntVal(sb.altar_light)}, {"fluid_type", JsonUIntVal(sb.fluid_type)},
            {"fluid_level", JsonUIntVal(sb.fluid_level)}, {"fluid_light", JsonUIntVal(sb.fluid_light)},
        });
    }
    for (const auto& b : biomes) {
        bio_a.emplace_back(Value::Object{
            {"id", Value(b.id)}, {"min_x_frac", JsonRealVal(b.min_x_frac)}, {"max_x_frac", JsonRealVal(b.max_x_frac)},
            {"elev_min", JsonRealVal(b.elev_min)}, {"temp_min", JsonRealVal(b.temp_min)}, {"temp_max", JsonRealVal(b.temp_max)},
            {"moist_min", JsonRealVal(b.moist_min)}, {"moist_max", JsonRealVal(b.moist_max)},
            {"height_offset", JsonRealVal(b.height_offset)},
            {"surface_cell", JsonUIntVal(b.surface_cell)}, {"subsurface_cell", JsonUIntVal(b.subsurface_cell)},
            {"deep_subsurface_cell", JsonUIntVal(b.deep_subsurface_cell)}, {"stone_cell", JsonUIntVal(b.stone_cell)},
            {"rare_surface_cell", JsonUIntVal(b.rare_surface_cell)}, {"rare_surface_mod", JsonUIntVal(b.rare_surface_mod)},
            {"wall_id", JsonUIntVal(b.wall_id)}, {"deep_wall_id", JsonUIntVal(b.deep_wall_id)},
            {"tree_chance_mod", JsonUIntVal(b.tree_chance_mod)},
            {"tree_trunk_cell", JsonUIntVal(b.tree_trunk_cell)}, {"tree_alt_trunk_cell", JsonUIntVal(b.tree_alt_trunk_cell)},
            {"tree_leaves_cell", JsonUIntVal(b.tree_leaves_cell)},
            {"flora_primary_cell", JsonUIntVal(b.flora_primary_cell)}, {"flora_secondary_cell", JsonUIntVal(b.flora_secondary_cell)},
            {"flora_grass_cell", JsonUIntVal(b.flora_grass_cell)},
            {"cave_fluid_type", JsonUIntVal(b.cave_fluid_type)}, {"cave_fluid_level", JsonUIntVal(b.cave_fluid_level)},
            {"cave_fluid_mod", JsonUIntVal(b.cave_fluid_mod)}, {"freeze_sea_surface", Value(b.freeze_sea_surface)},
        });
    }
    for (const auto& o : ores) {
        ore_a.emplace_back(Value::Object{
            {"cell_id", JsonUIntVal(o.cell_id)}, {"min_y", JsonIntVal(o.min_y)}, {"max_y", JsonIntVal(o.max_y)},
            {"min_y_frac", JsonRealVal(o.min_y_frac)}, {"max_y_frac", JsonRealVal(o.max_y_frac)},
            {"chance_per_1000", JsonUIntVal(o.chance_per_1000)}, {"light_level", JsonUIntVal(o.light_level)},
        });
    }
    for (const auto& sm : seed_modifiers) {
        smod_a.emplace_back(Value::Object{
            {"seed_text", Value(sm.seed_text)}, {"force_biome", Value(sm.force_biome)},
            {"force_biome_min_x_frac", JsonRealVal(sm.force_biome_min_x_frac)},
            {"cave_threshold_override", JsonRealVal(sm.cave_threshold_override)},
        });
    }
    for (const auto& as : armor_sets) {
        aset_a.emplace_back(Value::Object{
            {"set_id", Value(as.set_id)}, {"bonus_defense", JsonIntVal(as.bonus_defense)},
            {"bonus_damage_mult", JsonRealVal(as.bonus_damage_mult)}, {"bonus_speed_mult", JsonRealVal(as.bonus_speed_mult)},
        });
    }
    for (const auto& m : msnt_milestones) {
        msnt_a.emplace_back(Value::Object{
            {"node_id", JsonUIntVal(m.node_id)}, {"parent_node_id", JsonUIntVal(m.parent_node_id)},
            {"key", Value(m.key)}, {"trigger_boss_key", Value(m.trigger_boss_key)}, {"fact_bit", JsonUIntVal(m.fact_bit)},
        });
    }
    Value::Array loot;
    for (const auto& drop : defeat_drops) loot.emplace_back(Value::Object{
        {"class_tag", Value(drop.class_tag)}, {"item_id", JsonUIntVal(drop.item_id)}, {"count", JsonUIntVal(drop.count)}});
    for (const auto& f : fauna_kinds) fauna_a.emplace_back(f);
    for (const auto& h : hostile_kinds) host_a.emplace_back(h);
    Value::Object components;
    for (const auto& [tag, names] : entity_components) {
        Value::Array fields;
        for (const auto& name : names) fields.emplace_back(name);
        components.emplace_back(tag, Value(std::move(fields)));
    }

    Value::Object encoded{
        {"catalog_id", Value(catalog_id)}, {"display_name", Value(display_name)},
        {"renderer_kind", Value(renderer_kind)},
        {"dimensions", JsonIntVal(dimensions)},
        {"chunk_sx", JsonIntVal(chunk_sx)}, {"chunk_sy", JsonIntVal(chunk_sy)}, {"chunk_sz", JsonIntVal(chunk_sz)},
        {"default_width", JsonIntVal(default_width)}, {"default_height", JsonIntVal(default_height)},
        {"sea_level", JsonIntVal(sea_level)}, {"generator_profile", Value(generator_profile)},
        {"bedrock_cell", JsonUIntVal(bedrock_cell)}, {"default_stone_cell", JsonUIntVal(default_stone_cell)},
        {"beach_primary_cell", JsonUIntVal(beach_primary_cell)}, {"beach_secondary_cell", JsonUIntVal(beach_secondary_cell)},
        {"ice_cell", JsonUIntVal(ice_cell)},
        {"lamp_off_cell", JsonUIntVal(lamp_off_cell)}, {"lamp_on_cell", JsonUIntVal(lamp_on_cell)},
        {"wire_cell", JsonUIntVal(wire_cell)}, {"fire_cell", JsonUIntVal(fire_cell)},
        {"water_cell", JsonUIntVal(water_cell)}, {"lava_cell", JsonUIntVal(lava_cell)},
        {"tnt_cell", JsonUIntVal(tnt_cell)}, {"flint_item", JsonUIntVal(flint_item)},
        {"furnace_cell", JsonUIntVal(furnace_cell)}, {"furnace_lit_cell", JsonUIntVal(furnace_lit_cell)},
        {"actuator_solid_cell", JsonUIntVal(actuator_solid_cell)}, {"actuator_open_cell", JsonUIntVal(actuator_open_cell)},
        {"cavern_bonus_cell", JsonUIntVal(cavern_bonus_cell)}, {"cavern_bonus_mod", JsonUIntVal(cavern_bonus_mod)},
        {"cavern_bonus_light", JsonUIntVal(cavern_bonus_light)},
        {"cave_threshold", JsonRealVal(cave_threshold)}, {"cave_lava_max_y", JsonIntVal(cave_lava_max_y)},
        {"enclosure_housing_enabled", Value(enclosure_housing_enabled)},
        {"multi_channel_wires_enabled", Value(multi_channel_wires_enabled)},
        {"hunger_enabled", Value(hunger_enabled)}, {"mana_enabled", Value(mana_enabled)},
        {"cells", Value(std::move(cells_a))}, {"walls", Value(std::move(walls_a))},
        {"items", Value(std::move(items_a))}, {"recipes", Value(std::move(recipes_a))},
        {"smelt_recipes", Value(std::move(smelt_a))}, {"fuels", Value(std::move(fuels_a))},
        {"prefixes", Value(std::move(pref_a))}, {"fluid_reactions", Value(std::move(fr_a))},
        {"shimmer_transmutations", Value(std::move(tr_a))}, {"bosses", Value(std::move(boss_a))},
        {"defeat_drops", Value(std::move(loot))}, {"simulation_distance", JsonUIntVal(static_cast<std::uint64_t>(simulation_distance))},
        {"npc_archetypes", Value(std::move(npc_a))}, {"starter_kit", Value(std::move(kit_a))},
        {"structure_templates", Value(std::move(struct_a))}, {"stratum_bands", Value(std::move(strata_a))},
        {"biomes", Value(std::move(bio_a))}, {"ores", Value(std::move(ore_a))},
        {"seed_modifiers", Value(std::move(smod_a))}, {"armor_sets", Value(std::move(aset_a))},
        {"msnt_milestones", Value(std::move(msnt_a))},
        {"fauna_kinds", Value(std::move(fauna_a))}, {"hostile_kinds", Value(std::move(host_a))},
        {"hud_schema", hud_schema}, {"controls_schema", controls_schema},
        {"audio_cues", audio_cues}, {"portal_targets", portal_targets},
    };
    if (!components.empty()) encoded.emplace_back("entity_components", Value(std::move(components)));
    return Value(std::move(encoded));
}

bool GenericContentCatalog::FromValue(const core::Value& v, GenericContentCatalog& out) {
    if (!std::holds_alternative<core::Value::Object>(v.data)) return false;
    out = GenericContentCatalog{};
    out.catalog_id = ReadStrDef(v, "catalog_id");
    if (const auto* configured = core::Member(v, "entity_components")) {
        const auto* object = std::get_if<core::Value::Object>(&configured->data);
        if (!object) return false;
        const auto bindings = BuildGenericWorldFieldBindings();
        for (const auto& [tag, value] : *object) {
            const auto* names = std::get_if<core::Value::Array>(&value.data);
            if (!names || (tag != "item_stack" && tag != "dropped_item" && tag != "chunk" &&
                           tag != "projectile" && tag != "block_entity")) return false;
            auto& components = out.entity_components[tag];
            for (const auto& entry : *names) {
                const auto* name = std::get_if<std::string>(&entry.data);
                if (!name || !components.insert(*name).second ||
                    std::none_of(bindings.begin(), bindings.end(), [&](const auto& binding) { return binding.key.first == *name; })) return false;
            }
            if (!components.contains("meta")) return false;
        }
    }
    out.display_name = ReadStrDef(v, "display_name", out.catalog_id);
    out.renderer_kind = ReadStrDef(v, "renderer_kind", "generic_actor_view");
    out.dimensions = static_cast<std::int32_t>(ReadI64(v, "dimensions", 0));
    out.chunk_sx = static_cast<std::int32_t>(ReadI64(v, "chunk_sx", 16));
    out.chunk_sy = static_cast<std::int32_t>(ReadI64(v, "chunk_sy", 16));
    out.chunk_sz = static_cast<std::int32_t>(ReadI64(v, "chunk_sz", out.dimensions == 3 ? 16 : 1));
    out.default_width = static_cast<std::int32_t>(ReadI64(v, "default_width", 320));
    out.default_height = static_cast<std::int32_t>(ReadI64(v, "default_height", 160));
    out.sea_level = static_cast<std::int32_t>(ReadI64(v, "sea_level", 36));
    out.generator_profile = ReadStrDef(v, "generator_profile", "flat_grid");
    out.bedrock_cell = static_cast<std::uint16_t>(ReadI64(v, "bedrock_cell", 0));
    out.default_stone_cell = static_cast<std::uint16_t>(ReadI64(v, "default_stone_cell", 0));
    out.beach_primary_cell = static_cast<std::uint16_t>(ReadI64(v, "beach_primary_cell", 0));
    out.beach_secondary_cell = static_cast<std::uint16_t>(ReadI64(v, "beach_secondary_cell", 0));
    out.ice_cell = static_cast<std::uint16_t>(ReadI64(v, "ice_cell", 0));
    out.lamp_off_cell = static_cast<std::uint16_t>(ReadI64(v, "lamp_off_cell", 0));
    out.lamp_on_cell = static_cast<std::uint16_t>(ReadI64(v, "lamp_on_cell", 0));
    out.wire_cell = static_cast<std::uint16_t>(ReadI64(v, "wire_cell", 0));
    out.fire_cell = static_cast<std::uint16_t>(ReadI64(v, "fire_cell", 0));
    out.water_cell = static_cast<std::uint16_t>(ReadI64(v, "water_cell", 0));
    out.lava_cell = static_cast<std::uint16_t>(ReadI64(v, "lava_cell", 0));
    out.tnt_cell = static_cast<std::uint16_t>(ReadI64(v, "tnt_cell", 0));
    out.flint_item = static_cast<std::uint16_t>(ReadI64(v, "flint_item", 0));
    out.furnace_cell = static_cast<std::uint16_t>(ReadI64(v, "furnace_cell", 0));
    out.furnace_lit_cell = static_cast<std::uint16_t>(ReadI64(v, "furnace_lit_cell", 0));
    out.actuator_solid_cell = static_cast<std::uint16_t>(ReadI64(v, "actuator_solid_cell", 0));
    out.actuator_open_cell = static_cast<std::uint16_t>(ReadI64(v, "actuator_open_cell", 0));
    out.cavern_bonus_cell = static_cast<std::uint16_t>(ReadI64(v, "cavern_bonus_cell", 0));
    out.cavern_bonus_mod = static_cast<std::uint32_t>(ReadI64(v, "cavern_bonus_mod", 0));
    out.cavern_bonus_light = static_cast<std::uint8_t>(ReadI64(v, "cavern_bonus_light", 0));
    out.cave_threshold = ReadF64(v, "cave_threshold", 0.65);
    out.cave_lava_max_y = static_cast<std::int32_t>(ReadI64(v, "cave_lava_max_y", 10));
    out.enclosure_housing_enabled = ReadBoolDef(v, "enclosure_housing_enabled", false);
    out.multi_channel_wires_enabled = ReadBoolDef(v, "multi_channel_wires_enabled", false);
    out.hunger_enabled = ReadBoolDef(v, "hunger_enabled", false);
    out.mana_enabled = ReadBoolDef(v, "mana_enabled", false);

    auto arr_of = [&](std::string_view key) -> const core::Value::Array* {
        const auto* m = core::Member(v, key);
        return m ? std::get_if<core::Value::Array>(&m->data) : nullptr;
    };

    if (const auto* a = arr_of("cells")) {
        for (const auto& el : *a) {
            GenericCellDef c;
            c.id = static_cast<std::uint16_t>(ReadI64(el, "id", 0));
            c.key = ReadStrDef(el, "key");
            c.name = ReadStrDef(el, "name");
            c.solid = ReadBoolDef(el, "solid", true);
            c.transparent = ReadBoolDef(el, "transparent", false);
            c.platform = ReadBoolDef(el, "platform", false);
            c.climbable = ReadBoolDef(el, "climbable", false);
            c.flammable = ReadBoolDef(el, "flammable", false);
            c.liquid = ReadBoolDef(el, "liquid", false);
            c.interactive = ReadBoolDef(el, "interactive", false);
            c.hazardous = ReadBoolDef(el, "hazardous", false);
            c.fluid_type = static_cast<std::uint8_t>(ReadI64(el, "fluid_type", 0));
            c.hazard_damage = static_cast<std::uint16_t>(ReadI64(el, "hazard_damage", c.fluid_type == 2 ? 4 : 0));
            if (c.fluid_type == 2) c.hazardous = true;
            c.light_r = static_cast<std::uint8_t>(ReadI64(el, "light_r", 0));
            c.light_g = static_cast<std::uint8_t>(ReadI64(el, "light_g", 0));
            c.light_b = static_cast<std::uint8_t>(ReadI64(el, "light_b", 0));
            c.hardness = static_cast<std::uint16_t>(ReadI64(el, "hardness", 1));
            c.drop_item = static_cast<std::uint16_t>(ReadI64(el, "drop_item", 0));
            c.toggle_pair_id = static_cast<std::uint16_t>(ReadI64(el, "toggle_pair_id", 0));
            c.block_entity_kind = ReadStrDef(el, "block_entity_kind");
            c.color_hex = ReadStrDef(el, "color_hex", "#808080");
            out.cells.push_back(std::move(c));
        }
    }
    if (const auto* a = arr_of("walls")) {
        for (const auto& el : *a) {
            out.walls.push_back({
                static_cast<std::uint8_t>(ReadI64(el, "id", 0)),
                ReadStrDef(el, "key"), ReadStrDef(el, "name"), ReadStrDef(el, "color_hex", "#404040"),
            });
        }
    }
    if (const auto* a = arr_of("items")) {
        for (const auto& el : *a) {
            GenericItemDef it;
            it.id = static_cast<std::uint16_t>(ReadI64(el, "id", 0));
            it.key = ReadStrDef(el, "key");
            it.name = ReadStrDef(el, "name");
            it.category = ReadStrDef(el, "category");
            it.meaning = ReadStrDef(el, "meaning");
            it.place_cell = static_cast<std::uint16_t>(ReadI64(el, "place_cell", 0));
            it.place_wall = static_cast<std::uint8_t>(ReadI64(el, "place_wall", 0));
            it.pick_power = static_cast<std::int32_t>(ReadI64(el, "pick_power", 0));
            it.attack = static_cast<std::int32_t>(ReadI64(el, "attack", 1));
            it.mana_cost = static_cast<std::int32_t>(ReadI64(el, "mana_cost", 0));
            it.defense = static_cast<std::int32_t>(ReadI64(el, "defense", 0));
            it.heal_hp = static_cast<std::int32_t>(ReadI64(el, "heal_hp", 0));
            it.heal_mana = static_cast<std::int32_t>(ReadI64(el, "heal_mana", 0));
            it.feed_hunger = static_cast<std::int32_t>(ReadI64(el, "feed_hunger", 0));
            it.permanent_max_hp = static_cast<std::int32_t>(ReadI64(el, "permanent_max_hp", 0));
            it.permanent_max_mana = static_cast<std::int32_t>(ReadI64(el, "permanent_max_mana", 0));
            it.max_durability = static_cast<std::int32_t>(ReadI64(el, "max_durability", 0));
            const std::int64_t pc = ReadI64(el, "price_copper", -1);
            it.price_copper = static_cast<std::int32_t>(pc >= 0 ? pc : ReadI64(el, "price_silver", 1) * 100);
            it.accessory_effect = ReadStrDef(el, "accessory_effect");
            it.armor_set_id = ReadStrDef(el, "armor_set_id");
            it.summon_boss_key = ReadStrDef(el, "summon_boss_key");
            it.status_effect = ReadStrDef(el, "status_effect");
            it.potion_cooldown_ticks = static_cast<std::int32_t>(ReadI64(el, "potion_cooldown_ticks", 0));
            it.ammo_item_id = static_cast<std::uint16_t>(ReadI64(el, "ammo_item_id", 0));
            it.icon_color = ReadStrDef(el, "icon_color", "#c0c8d8");
            out.items.push_back(std::move(it));
        }
    }
    if (const auto* a = arr_of("recipes")) {
        for (const auto& el : *a) {
            GenericRecipeDef r;
            r.id = ReadStrDef(el, "id");
            r.station_cell = static_cast<std::uint16_t>(ReadI64(el, "station_cell", 0));
            r.output_item = static_cast<std::uint16_t>(ReadI64(el, "output_item", 0));
            r.output_count = static_cast<std::uint16_t>(ReadI64(el, "output_count", 1));
            if (const auto* inm = core::Member(el, "inputs")) {
                if (const auto* ina = std::get_if<core::Value::Array>(&inm->data)) {
                    for (const auto& ie : *ina) {
                        r.inputs.emplace_back(
                            static_cast<std::uint16_t>(ReadI64(ie, "item", 0)),
                            static_cast<std::uint16_t>(ReadI64(ie, "count", 1)));
                    }
                }
            }
            out.recipes.push_back(std::move(r));
        }
    }
    if (const auto* a = arr_of("smelt_recipes")) {
        for (const auto& el : *a) {
            out.smelt_recipes.push_back({
                ReadStrDef(el, "id"),
                static_cast<std::uint16_t>(ReadI64(el, "input_item", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "output_item", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "output_count", 1)),
                static_cast<std::int32_t>(ReadI64(el, "cook_ticks", 10)),
            });
        }
    }
    if (const auto* a = arr_of("fuels")) {
        for (const auto& el : *a) {
            out.fuels.push_back({
                static_cast<std::uint16_t>(ReadI64(el, "item_id", 0)),
                static_cast<std::int32_t>(ReadI64(el, "burn_ticks", 20)),
            });
        }
    }
    if (const auto* a = arr_of("prefixes")) {
        for (const auto& el : *a) {
            const std::int64_t rc = ReadI64(el, "reforge_cost_copper", -1);
            out.prefixes.push_back({
                ReadStrDef(el, "id"), ReadStrDef(el, "name"),
                ReadF64(el, "damage_mult", 1.0),
                static_cast<std::int32_t>(ReadI64(el, "defense_bonus", 0)),
                static_cast<std::int32_t>(ReadI64(el, "pick_bonus", 0)),
                static_cast<std::int32_t>(rc >= 0 ? rc : ReadI64(el, "reforge_cost_silver", 5) * 100),
            });
        }
    }
    if (const auto* a = arr_of("fluid_reactions")) {
        for (const auto& el : *a) {
            out.fluid_reactions.push_back({
                static_cast<std::uint8_t>(ReadI64(el, "fluid_a", 0)),
                static_cast<std::uint8_t>(ReadI64(el, "fluid_b", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "product_cell", 0)),
            });
        }
    }
    if (const auto* a = arr_of("shimmer_transmutations")) {
        for (const auto& el : *a) {
            out.shimmer_transmutations.push_back({
                static_cast<std::uint16_t>(ReadI64(el, "input_item", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "output_item", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "output_count", 1)),
            });
        }
    }
    const auto simulation_distance = ReadI64(v, "simulation_distance", 0);
    if (simulation_distance < 0 || simulation_distance > 1024) return false;
    out.simulation_distance = static_cast<std::int32_t>(simulation_distance);
    if (core::Member(v, "defeat_drops")) {
        const auto* drops = arr_of("defeat_drops");
        if (!drops) return false;
        for (const auto& row : *drops) {
            const auto tag = ReadStrDef(row, "class_tag");
            const auto item = ReadI64(row, "item_id", 0), count = ReadI64(row, "count", 0);
            if (tag.empty() || item <= 0 || item > 65535 || count <= 0 || count > 65535 ||
                !out.FindItem(static_cast<std::uint16_t>(item))) return false;
            out.defeat_drops.push_back({tag, static_cast<std::uint16_t>(item), static_cast<std::uint16_t>(count)});
        }
    }
    if (const auto* a = arr_of("bosses")) {
        for (const auto& el : *a) {
            out.bosses.push_back({
                ReadStrDef(el, "key"), ReadStrDef(el, "name"),
                ReadF64(el, "max_hp", 300.0), ReadF64(el, "contact_damage", 18.0),
                ReadF64(el, "half_x", 0.9), ReadF64(el, "half_y", 1.4), ReadF64(el, "half_z", 0.9),
                static_cast<std::uint16_t>(ReadI64(el, "reward_item", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "reward_count", 1)),
                ReadBoolDef(el, "triggers_awakened_mode", false),
                static_cast<std::uint16_t>(ReadI64(el, "awakened_seed_ore_cell", 0)),
                static_cast<std::uint32_t>(ReadI64(el, "msnt_node_id", 0)),
            });
        }
    }
    if (const auto* a = arr_of("npc_archetypes")) {
        for (const auto& el : *a) {
            GenericNpcArchetypeDef n;
            n.role = ReadStrDef(el, "role");
            n.name = ReadStrDef(el, "name");
            n.preferred_biome = ReadStrDef(el, "preferred_biome");
            auto parse_shop = [](const core::Value& obj, std::string_view k,
                                 std::vector<std::pair<std::uint16_t, std::int32_t>>& dst) {
                if (const auto* sm = core::Member(obj, k)) {
                    if (const auto* sa = std::get_if<core::Value::Array>(&sm->data)) {
                        for (const auto& se : *sa) {
                            const std::int64_t pc = ReadI64(se, "price_copper", -1);
                            dst.emplace_back(
                                static_cast<std::uint16_t>(ReadI64(se, "item_id", 0)),
                                static_cast<std::int32_t>(pc >= 0 ? pc : ReadI64(se, "price_silver", 1) * 100));
                        }
                    }
                }
            };
            parse_shop(el, "shop_items", n.shop_items);
            parse_shop(el, "awakened_shop_items", n.awakened_shop_items);
            out.npc_archetypes.push_back(std::move(n));
        }
    }
    if (const auto* a = arr_of("starter_kit")) {
        for (const auto& el : *a) {
            out.starter_kit.push_back({
                static_cast<std::uint16_t>(ReadI64(el, "item_id", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "count", 1)),
                static_cast<std::int32_t>(ReadI64(el, "durability", 0)),
                ReadStrDef(el, "prefix"),
            });
        }
    }
    if (const auto* a = arr_of("structure_templates")) {
        for (const auto& el : *a) {
            GenericStructureTemplateDef st;
            st.id = ReadStrDef(el, "id");
            st.shape = ReadStrDef(el, "shape", "box_room");
            st.anchor_mode = ReadStrDef(el, "anchor_mode", "fixed_surface");
            st.anchor_x = static_cast<std::int32_t>(ReadI64(el, "anchor_x", 0));
            st.anchor_y = static_cast<std::int32_t>(ReadI64(el, "anchor_y", 0));
            st.anchor_z = static_cast<std::int32_t>(ReadI64(el, "anchor_z", 0));
            st.anchor_x_num = static_cast<std::int32_t>(ReadI64(el, "anchor_x_num", 1));
            st.anchor_x_den = static_cast<std::int32_t>(ReadI64(el, "anchor_x_den", 2));
            st.anchor_y_num = static_cast<std::int32_t>(ReadI64(el, "anchor_y_num", 1));
            st.anchor_y_den = static_cast<std::int32_t>(ReadI64(el, "anchor_y_den", 2));
            st.alt_seed_text = ReadStrDef(el, "alt_seed_text");
            st.alt_anchor_x_num = static_cast<std::int32_t>(ReadI64(el, "alt_anchor_x_num", 1));
            st.alt_anchor_x_den = static_cast<std::int32_t>(ReadI64(el, "alt_anchor_x_den", 2));
            st.min_dx = static_cast<std::int32_t>(ReadI64(el, "min_dx", 0));
            st.max_dx = static_cast<std::int32_t>(ReadI64(el, "max_dx", 0));
            st.min_dy = static_cast<std::int32_t>(ReadI64(el, "min_dy", 0));
            st.max_dy = static_cast<std::int32_t>(ReadI64(el, "max_dy", 0));
            st.min_dz = static_cast<std::int32_t>(ReadI64(el, "min_dz", 0));
            st.max_dz = static_cast<std::int32_t>(ReadI64(el, "max_dz", 0));
            st.exclude_trees_pad = static_cast<std::int32_t>(ReadI64(el, "exclude_trees_pad", 0));
            st.interior_wall = static_cast<std::uint8_t>(ReadI64(el, "interior_wall", 0));
            st.fill_wall_edges = ReadBoolDef(el, "fill_wall_edges", false);
            st.floor_cell = static_cast<std::uint16_t>(ReadI64(el, "floor_cell", 0));
            st.ceiling_cell = static_cast<std::uint16_t>(ReadI64(el, "ceiling_cell", 0));
            st.wall_cell = static_cast<std::uint16_t>(ReadI64(el, "wall_cell", 0));
            st.roof_edge_cell = static_cast<std::uint16_t>(ReadI64(el, "roof_edge_cell", 0));
            st.window_cell = static_cast<std::uint16_t>(ReadI64(el, "window_cell", 0));
            st.window_dy = static_cast<std::int32_t>(ReadI64(el, "window_dy", 0));
            st.surface_cell = static_cast<std::uint16_t>(ReadI64(el, "surface_cell", 0));
            st.subsurface_cell = static_cast<std::uint16_t>(ReadI64(el, "subsurface_cell", 0));
            st.deep_cell = static_cast<std::uint16_t>(ReadI64(el, "deep_cell", 0));
            st.fill_fluid_type = static_cast<std::uint8_t>(ReadI64(el, "fill_fluid_type", 0));
            st.fill_fluid_level = static_cast<std::uint8_t>(ReadI64(el, "fill_fluid_level", 0));
            st.fill_fluid_min_dy = static_cast<std::int32_t>(ReadI64(el, "fill_fluid_min_dy", 0));
            st.fill_fluid_light = static_cast<std::uint8_t>(ReadI64(el, "fill_fluid_light", 0));
            if (const auto* cm = core::Member(el, "cells")) {
                if (const auto* ca = std::get_if<core::Value::Array>(&cm->data)) {
                    for (const auto& ce : *ca) {
                        st.cells.push_back({
                            static_cast<std::int32_t>(ReadI64(ce, "dx", 0)),
                            static_cast<std::int32_t>(ReadI64(ce, "dy", 0)),
                            static_cast<std::int32_t>(ReadI64(ce, "dz", 0)),
                            static_cast<std::uint16_t>(ReadI64(ce, "fg_cell", 0)),
                            static_cast<std::uint8_t>(ReadI64(ce, "wall", 0)),
                            static_cast<std::uint8_t>(ReadI64(ce, "fluid_type", 0)),
                            static_cast<std::uint8_t>(ReadI64(ce, "fluid_level", 0)),
                            static_cast<std::uint8_t>(ReadI64(ce, "light_level", 0)),
                            ReadBoolDef(ce, "clear_cell", false),
                        });
                    }
                }
            }
            out.structure_templates.push_back(std::move(st));
        }
    }
    if (const auto* a = arr_of("stratum_bands")) {
        for (const auto& el : *a) {
            out.stratum_bands.push_back({
                ReadStrDef(el, "id"),
                static_cast<std::int32_t>(ReadI64(el, "start_y_from_bottom_div", 5)),
                static_cast<std::int32_t>(ReadI64(el, "floor_band_depth", 10)),
                static_cast<std::int32_t>(ReadI64(el, "lava_top_from_bottom", 6)),
                static_cast<std::int32_t>(ReadI64(el, "lava_bottom_from_bottom", 4)),
                static_cast<std::int32_t>(ReadI64(el, "bridge_y_from_bottom", 8)),
                static_cast<std::int32_t>(ReadI64(el, "bridge_half_span", 40)),
                static_cast<std::int32_t>(ReadI64(el, "bridge_step", 4)),
                static_cast<std::uint16_t>(ReadI64(el, "bridge_cell", 0)),
                static_cast<std::uint8_t>(ReadI64(el, "wall_id", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "filler_cell", 0)),
                static_cast<std::uint16_t>(ReadI64(el, "ore_cell", 0)),
                static_cast<std::uint32_t>(ReadI64(el, "ore_floor_mod", 12)),
                static_cast<std::uint32_t>(ReadI64(el, "ore_cave_mod", 14)),
                static_cast<std::int32_t>(ReadI64(el, "altar_dy", 2)),
                static_cast<std::uint16_t>(ReadI64(el, "altar_cell", 0)),
                static_cast<std::uint8_t>(ReadI64(el, "altar_light", 10)),
                static_cast<std::uint8_t>(ReadI64(el, "fluid_type", 2)),
                static_cast<std::uint8_t>(ReadI64(el, "fluid_level", 200)),
                static_cast<std::uint8_t>(ReadI64(el, "fluid_light", 14)),
            });
        }
    }
    if (const auto* a = arr_of("biomes")) {
        for (const auto& el : *a) {
            GenericBiomeDef b;
            b.id = ReadStrDef(el, "id");
            b.min_x_frac = ReadF64(el, "min_x_frac", 0.0);
            b.max_x_frac = ReadF64(el, "max_x_frac", 1.0);
            b.elev_min = ReadF64(el, "elev_min", 0.0);
            b.temp_min = ReadF64(el, "temp_min", 0.0);
            b.temp_max = ReadF64(el, "temp_max", 1.0);
            b.moist_min = ReadF64(el, "moist_min", 0.0);
            b.moist_max = ReadF64(el, "moist_max", 1.0);
            b.height_offset = ReadF64(el, "height_offset", 0.0);
            b.surface_cell = static_cast<std::uint16_t>(ReadI64(el, "surface_cell", 1));
            b.subsurface_cell = static_cast<std::uint16_t>(ReadI64(el, "subsurface_cell", 2));
            b.deep_subsurface_cell = static_cast<std::uint16_t>(ReadI64(el, "deep_subsurface_cell", 0));
            b.stone_cell = static_cast<std::uint16_t>(ReadI64(el, "stone_cell", 3));
            b.rare_surface_cell = static_cast<std::uint16_t>(ReadI64(el, "rare_surface_cell", 0));
            b.rare_surface_mod = static_cast<std::uint32_t>(ReadI64(el, "rare_surface_mod", 0));
            b.wall_id = static_cast<std::uint8_t>(ReadI64(el, "wall_id", 1));
            b.deep_wall_id = static_cast<std::uint8_t>(ReadI64(el, "deep_wall_id", 2));
            b.tree_chance_mod = static_cast<std::uint32_t>(ReadI64(el, "tree_chance_mod", 0));
            b.tree_trunk_cell = static_cast<std::uint16_t>(ReadI64(el, "tree_trunk_cell", 0));
            b.tree_alt_trunk_cell = static_cast<std::uint16_t>(ReadI64(el, "tree_alt_trunk_cell", 0));
            b.tree_leaves_cell = static_cast<std::uint16_t>(ReadI64(el, "tree_leaves_cell", 0));
            b.flora_primary_cell = static_cast<std::uint16_t>(ReadI64(el, "flora_primary_cell", 0));
            b.flora_secondary_cell = static_cast<std::uint16_t>(ReadI64(el, "flora_secondary_cell", 0));
            b.flora_grass_cell = static_cast<std::uint16_t>(ReadI64(el, "flora_grass_cell", 0));
            b.cave_fluid_type = static_cast<std::uint8_t>(ReadI64(el, "cave_fluid_type", 0));
            b.cave_fluid_level = static_cast<std::uint8_t>(ReadI64(el, "cave_fluid_level", 0));
            b.cave_fluid_mod = static_cast<std::uint32_t>(ReadI64(el, "cave_fluid_mod", 0));
            b.freeze_sea_surface = ReadBoolDef(el, "freeze_sea_surface", false);
            out.biomes.push_back(std::move(b));
        }
    }
    if (const auto* a = arr_of("ores")) {
        for (const auto& el : *a) {
            out.ores.push_back({
                static_cast<std::uint16_t>(ReadI64(el, "cell_id", 0)),
                static_cast<std::int32_t>(ReadI64(el, "min_y", 0)),
                static_cast<std::int32_t>(ReadI64(el, "max_y", 96)),
                ReadF64(el, "min_y_frac", 0.0),
                ReadF64(el, "max_y_frac", 1.0),
                static_cast<std::uint32_t>(ReadI64(el, "chance_per_1000", 10)),
                static_cast<std::uint8_t>(ReadI64(el, "light_level", 0)),
            });
        }
    }
    if (const auto* a = arr_of("seed_modifiers")) {
        for (const auto& el : *a) {
            out.seed_modifiers.push_back({
                ReadStrDef(el, "seed_text"),
                ReadStrDef(el, "force_biome"),
                ReadF64(el, "force_biome_min_x_frac", 0.0),
                ReadF64(el, "cave_threshold_override", 0.0),
            });
        }
    }
    if (const auto* a = arr_of("armor_sets")) {
        for (const auto& el : *a) {
            out.armor_sets.push_back({
                ReadStrDef(el, "set_id"),
                static_cast<std::int32_t>(ReadI64(el, "bonus_defense", 0)),
                ReadF64(el, "bonus_damage_mult", 1.0),
                ReadF64(el, "bonus_speed_mult", 1.0),
            });
        }
    }
    if (const auto* a = arr_of("msnt_milestones")) {
        for (const auto& el : *a) {
            out.msnt_milestones.push_back({
                static_cast<std::uint32_t>(ReadI64(el, "node_id", 1)),
                static_cast<std::uint32_t>(ReadI64(el, "parent_node_id", 0xFFFFFFFFLL)),
                ReadStrDef(el, "key"),
                ReadStrDef(el, "trigger_boss_key"),
                static_cast<std::uint64_t>(ReadI64(el, "fact_bit", 1)),
            });
        }
    }
    if (const auto* a = arr_of("fauna_kinds")) {
        for (const auto& el : *a) if (const auto* s = std::get_if<std::string>(&el.data)) out.fauna_kinds.push_back(*s);
    }
    if (const auto* a = arr_of("hostile_kinds")) {
        for (const auto& el : *a) if (const auto* s = std::get_if<std::string>(&el.data)) out.hostile_kinds.push_back(*s);
    }
    if (const auto* m = core::Member(v, "hud_schema")) out.hud_schema = *m;
    if (const auto* m = core::Member(v, "controls_schema")) out.controls_schema = *m;
    if (const auto* m = core::Member(v, "audio_cues")) out.audio_cues = *m;
    if (const auto* m = core::Member(v, "portal_targets")) out.portal_targets = *m;
    return true;
}

kernel::RelationOptions BuildGenericWorldRelationOptions(std::string source_id) {
    using namespace kernel;
    RelationOptions opts;
    opts.limits.schema_version = 1;
    opts.limits.source = {source_id, 1, 1};
    opts.limits.max_type_declarations = 64;
    opts.limits.max_roles_per_type = 16;
    opts.limits.max_facts = 65536;
    opts.limits.max_endpoints_per_fact = 8;
    opts.limits.max_attributes_per_fact = 16;
    opts.limits.max_effects_per_settlement = 4096;

    auto make_binary = [&](RelationTypeKey key, std::string meaning,
                           std::string src_meaning, bool src_unique,
                           std::string dst_meaning, bool dst_unique) {
        RelationTypeDefinition def;
        def.key = key;
        def.meaning = std::move(meaning);
        def.source = {source_id, 1, key.type_id};
        def.roles = {
            RelationRoleDefinition{GenericWorldRelations::kRoleSrc, std::move(src_meaning), 1, 1, src_unique},
            RelationRoleDefinition{GenericWorldRelations::kRoleDst, std::move(dst_meaning), 1, 1, dst_unique},
        };
        return def;
    };

    {
        auto def = make_binary(GenericWorldRelations::kRelContains, "container_contains_item", "container", false, "item", true);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::SIGNED_INTEGER, true, "slot_index", "slot"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelEquipped, "holder_equipped_item", "holder", false, "item", true);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::SIGNED_INTEGER, true, "equip_slot", "slot"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelTargets, "seeker_targets_entity", "seeker", false, "target", false);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::REAL, false, "threat_weight", "weight"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelAnchoredTo, "cell_node_anchored_to_world", "node", true, "anchor", false);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::SIGNED_INTEGER, true, "anchor_x", "cell"});
        def.attributes.emplace(2u, RelationAttributeDefinition{2u, PropertyValueKind::SIGNED_INTEGER, true, "anchor_y", "cell"});
        def.attributes.emplace(3u, RelationAttributeDefinition{3u, PropertyValueKind::SIGNED_INTEGER, true, "anchor_z", "cell"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelSignalLink, "signal_source_to_sink", "source", false, "sink", false);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::SIGNED_INTEGER, true, "channel", "wire"});
        def.attributes.emplace(2u, RelationAttributeDefinition{2u, PropertyValueKind::SIGNED_INTEGER, false, "attenuation", "level"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelResidesIn, "resident_in_enclosure", "resident", true, "anchor", false);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::SIGNED_INTEGER, true, "room_x", "cell"});
        def.attributes.emplace(2u, RelationAttributeDefinition{2u, PropertyValueKind::SIGNED_INTEGER, true, "room_y", "cell"});
        def.attributes.emplace(3u, RelationAttributeDefinition{3u, PropertyValueKind::SIGNED_INTEGER, true, "room_z", "cell"});
        def.attributes.emplace(4u, RelationAttributeDefinition{4u, PropertyValueKind::REAL, false, "quality", "ratio"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelPortalLinked, "portal_linked_to_world", "portal", true, "anchor", false);
        def.attributes.emplace(1u, RelationAttributeDefinition{1u, PropertyValueKind::TEXT, true, "target_world", "world"});
        opts.types.emplace(def.key, std::move(def));
    }
    {
        auto def = make_binary(GenericWorldRelations::kRelOwnedBy, "entity_owned_by_actor", "owned", true, "owner", false);
        opts.types.emplace(def.key, std::move(def));
    }
    return opts;
}

std::vector<NativeFieldBinding> BuildGenericWorldFieldBindings() {
    using Kind = kernel::PropertyValueKind;
    using namespace GenericWorldFields;
    return {
        {{"meta", "class_tag"}, kClassTag, Kind::TEXT},
        {{"meta", "alive"}, kAlive, Kind::BOOLEAN},
        {{"meta", "name"}, kName, Kind::TEXT},
        {{"meta", "sub_kind"}, kSubKind, Kind::TEXT},
        {{"meta", "visibility_tier"}, kVisibilityTier, Kind::TEXT},
        {{"world", "seed_text"}, kSeedText, Kind::TEXT},
        {{"world", "seed_u64"}, kSeedU64, Kind::SIGNED_INTEGER},
        {{"world", "dimensions"}, kDimensions, Kind::SIGNED_INTEGER},
        {{"world", "world_width"}, kWorldWidth, Kind::SIGNED_INTEGER},
        {{"world", "world_height"}, kWorldHeight, Kind::SIGNED_INTEGER},
        {{"world", "tick"}, kWorldTick, Kind::SIGNED_INTEGER},
        {{"world", "day_time"}, kDayTime, Kind::REAL},
        {{"world", "weather"}, kWeather, Kind::TEXT},
        {{"world", "gravity_scale"}, kGravityScale, Kind::REAL},
        {{"world", "day_speed"}, kDaySpeed, Kind::REAL},
        {{"world", "fire_spread"}, kFireSpread, Kind::BOOLEAN},
        {{"world", "mob_spawn"}, kMobSpawn, Kind::BOOLEAN},
        {{"world", "pvp_enabled"}, kPvpEnabled, Kind::BOOLEAN},
        {{"world", "awakened_mode"}, kAwakenedMode, Kind::BOOLEAN},
        {{"world", "defeated_bosses_csv"}, kDefeatedBossesCsv, Kind::TEXT},
        {{"world", "active_fires_count"}, kActiveFiresCount, Kind::SIGNED_INTEGER},
        {{"world", "recent_chat"}, kRecentChat, Kind::TEXT},
        {{"world", "recent_audio_cue"}, kRecentAudioCue, Kind::TEXT},
        {{"world", "portal_ledger_csv"}, kPortalLedgerCsv, Kind::TEXT},
        {{"world", "content_catalog_ref"}, kContentCatalogRef, Kind::TEXT},
        {{"world", "msnt_committed_mask"}, kMsntCommittedMask, Kind::SIGNED_INTEGER},
        {{"spatial", "pos_x"}, kPosX, Kind::REAL},
        {{"spatial", "pos_y"}, kPosY, Kind::REAL},
        {{"spatial", "pos_z"}, kPosZ, Kind::REAL},
        {{"spatial", "vel_x"}, kVelX, Kind::REAL},
        {{"spatial", "vel_y"}, kVelY, Kind::REAL},
        {{"spatial", "vel_z"}, kVelZ, Kind::REAL},
        {{"spatial", "half_x"}, kHalfX, Kind::REAL},
        {{"spatial", "half_y"}, kHalfY, Kind::REAL},
        {{"spatial", "half_z"}, kHalfZ, Kind::REAL},
        {{"spatial", "yaw"}, kYaw, Kind::REAL},
        {{"spatial", "pitch"}, kPitch, Kind::REAL},
        {{"spatial", "grounded"}, kGrounded, Kind::BOOLEAN},
        {{"spatial", "spawn_x"}, kSpawnX, Kind::REAL},
        {{"spatial", "spawn_y"}, kSpawnY, Kind::REAL},
        {{"spatial", "spawn_z"}, kSpawnZ, Kind::REAL},
        {{"spatial", "game_mode"}, kGameMode, Kind::TEXT},
        {{"spatial", "presence_state"}, kPresenceState, Kind::TEXT},
        {{"vitality", "hp"}, kHp, Kind::REAL},
        {{"vitality", "max_hp"}, kMaxHp, Kind::REAL},
        {{"vitality", "mana"}, kMana, Kind::REAL},
        {{"vitality", "max_mana"}, kMaxMana, Kind::REAL},
        {{"vitality", "hunger"}, kHunger, Kind::REAL},
        {{"vitality", "max_hunger"}, kMaxHunger, Kind::REAL},
        {{"vitality", "breath"}, kBreath, Kind::REAL},
        {{"vitality", "fall_distance"}, kFallDistance, Kind::REAL},
        {{"vitality", "defense"}, kDefense, Kind::SIGNED_INTEGER},
        {{"vitality", "pick_power"}, kPickPower, Kind::SIGNED_INTEGER},
        {{"vitality", "attack_power"}, kAttackPower, Kind::SIGNED_INTEGER},
        {{"vitality", "wing_ticks"}, kWingTicks, Kind::SIGNED_INTEGER},
        {{"vitality", "xp"}, kXp, Kind::SIGNED_INTEGER},
        {{"vitality", "level"}, kLevel, Kind::SIGNED_INTEGER},
        {{"vitality", "potion_cooldown"}, kPotionCooldown, Kind::SIGNED_INTEGER},
        {{"vitality", "status_effects_csv"}, kStatusEffectsCsv, Kind::TEXT},
        {{"vitality", "armor_set_bonus"}, kArmorSetBonus, Kind::TEXT},
        {{"container", "max_slots"}, kMaxSlots, Kind::SIGNED_INTEGER},
        {{"container", "equip_slots"}, kEquipSlots, Kind::SIGNED_INTEGER},
        {{"container", "selected_slot"}, kSelectedSlot, Kind::SIGNED_INTEGER},
        {{"container", "currency_copper"}, kCurrencyCopper, Kind::SIGNED_INTEGER},
        {{"container", "input_seq"}, kInputSeq, Kind::SIGNED_INTEGER},
        {{"item", "item_id"}, kItemId, Kind::SIGNED_INTEGER},
        {{"item", "count"}, kItemCount, Kind::SIGNED_INTEGER},
        {{"item", "durability"}, kItemDurability, Kind::SIGNED_INTEGER},
        {{"item", "prefix"}, kItemPrefix, Kind::TEXT},
        {{"item", "pickup_tick"}, kPickupTick, Kind::SIGNED_INTEGER},
        {{"item", "expire_tick"}, kExpireTick, Kind::SIGNED_INTEGER},
        {{"item", "meaning"}, kItemMeaning, Kind::TEXT},
        {{"station", "cell_x"}, kCellX, Kind::SIGNED_INTEGER},
        {{"station", "cell_y"}, kCellY, Kind::SIGNED_INTEGER},
        {{"station", "cell_z"}, kCellZ, Kind::SIGNED_INTEGER},
        {{"station", "smelt_progress"}, kSmeltProgress, Kind::SIGNED_INTEGER},
        {{"station", "fuel_ticks"}, kFuelTicks, Kind::SIGNED_INTEGER},
        {{"station", "fuel_max"}, kFuelMax, Kind::SIGNED_INTEGER},
        {{"station", "active_long_action_id"}, kActiveLongActionId, Kind::SIGNED_INTEGER},
        {{"signal", "power"}, kSignalPower, Kind::SIGNED_INTEGER},
        {{"signal", "next_power"}, kSignalNextPower, Kind::SIGNED_INTEGER},
        {{"signal", "last_power"}, kSignalLastPower, Kind::SIGNED_INTEGER},
        {{"signal", "gate_op"}, kSignalGateOp, Kind::SIGNED_INTEGER},
        {{"signal", "timer_period"}, kSignalTimerPeriod, Kind::SIGNED_INTEGER},
        {{"signal", "dest_x"}, kSignalDestX, Kind::REAL},
        {{"signal", "dest_y"}, kSignalDestY, Kind::REAL},
        {{"signal", "dest_z"}, kSignalDestZ, Kind::REAL},
        {{"signal", "target_world"}, kTargetWorld, Kind::TEXT},
        {{"combat", "faction"}, kFaction, Kind::TEXT},
        {{"combat", "contact_damage"}, kContactDamage, Kind::REAL},
        {{"combat", "boss_phase"}, kBossPhase, Kind::SIGNED_INTEGER},
        {{"combat", "ai_cooldown"}, kAiCooldown, Kind::SIGNED_INTEGER},
        {{"combat", "owner_entity"}, kOwnerEntity, Kind::SIGNED_INTEGER},
        {{"combat", "pierce"}, kPierce, Kind::SIGNED_INTEGER},
        {{"combat", "proj_gravity"}, kProjGravity, Kind::REAL},
        {{"combat", "homing_accel"}, kHomingAccel, Kind::REAL},
        {{"combat", "expire_tick"}, kProjExpireTick, Kind::SIGNED_INTEGER},
        {{"cognition", "drive_hunger"}, kDriveHunger, Kind::REAL},
        {{"cognition", "drive_energy"}, kDriveEnergy, Kind::REAL},
        {{"cognition", "drive_safety"}, kDriveSafety, Kind::REAL},
        {{"cognition", "drive_social"}, kDriveSocial, Kind::REAL},
        {{"cognition", "top_goal"}, kTopGoal, Kind::TEXT},
        {{"cognition", "active_plan_csv"}, kActivePlanCsv, Kind::TEXT},
        {{"cognition", "beliefs_json"}, kBeliefsJson, Kind::TEXT},
        {{"cognition", "memories_json"}, kMemoriesJson, Kind::TEXT},
        {{"cognition", "trust_score"}, kTrustScore, Kind::SIGNED_INTEGER},
        {{"cognition", "happiness"}, kHappiness, Kind::REAL},
        {{"cognition", "home_valid"}, kHomeValid, Kind::BOOLEAN},
        {{"cognition", "control_mode"}, kControlMode, Kind::TEXT},
        {{"world", "resident_policy"}, kResidentPolicy, Kind::TEXT},
        {{"cognition", "resident_state"}, kResidentState, Kind::TEXT},
        {{"chunk", "cx"}, kChunkCx, Kind::SIGNED_INTEGER},
        {{"chunk", "cy"}, kChunkCy, Kind::SIGNED_INTEGER},
        {{"chunk", "cz"}, kChunkCz, Kind::SIGNED_INTEGER},
        {{"chunk", "chunk_rev"}, kChunkRev, Kind::SIGNED_INTEGER},
        {{"chunk", "blob_b64"}, kChunkBlobB64, Kind::TEXT},
        {{"world", "audio_x"}, kAudioX, Kind::REAL},
        {{"world", "audio_y"}, kAudioY, Kind::REAL},
        {{"world", "audio_z"}, kAudioZ, Kind::REAL},
        {{"world", "audio_event_seq"}, kAudioEventSeq, Kind::SIGNED_INTEGER},
        {{"world", "audio_event_rev"}, kAudioEventRev, Kind::SIGNED_INTEGER},
    };
}

} // namespace worldloom::package::construction
