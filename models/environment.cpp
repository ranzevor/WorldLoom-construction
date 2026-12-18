#include "construction.hpp"
#include <worldloom/core/sha256.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <unordered_set>

namespace worldloom::package::construction {

namespace {

[[nodiscard]] std::uint64_t SplitMix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

[[nodiscard]] std::uint64_t HashSeedText(std::string_view text) noexcept {
    if (text.empty()) return 20261127ULL;
    std::uint64_t parsed = 0;
    const auto res = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (res.ec == std::errc{} && res.ptr == text.data() + text.size()) return parsed;
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : text) { h ^= c; h *= 1099511628211ULL; }
    return h;
}

[[nodiscard]] std::uint64_t HashCoords2D(std::uint64_t seed, std::int64_t x, std::int64_t z) noexcept {
    std::uint64_t h = SplitMix64(seed ^ 0xA0761D6478BD642FULL);
    h = SplitMix64(h ^ static_cast<std::uint64_t>(x * 0x9E3779B97F4A7C15LL));
    return SplitMix64(h ^ static_cast<std::uint64_t>(z * 0xBF58476D1CE4E5B9LL));
}

[[nodiscard]] std::uint64_t HashCoords3D(std::uint64_t seed, std::int64_t x, std::int64_t y, std::int64_t z) noexcept {
    return SplitMix64(HashCoords2D(seed, x, z) ^ static_cast<std::uint64_t>(y * 0x94D049BB133111EBLL));
}

[[nodiscard]] double UnitRand2D(std::uint64_t seed, std::int64_t x, std::int64_t z) noexcept {
    return static_cast<double>(HashCoords2D(seed, x, z) >> 11) * (1.0 / 9007199254740992.0);
}

[[nodiscard]] double UnitRand3D(std::uint64_t seed, std::int64_t x, std::int64_t y, std::int64_t z) noexcept {
    return static_cast<double>(HashCoords3D(seed, x, y, z) >> 11) * (1.0 / 9007199254740992.0);
}

[[nodiscard]] double SmoothStep(double t) noexcept { return t * t * (3.0 - 2.0 * t); }
[[nodiscard]] double Lerp(double a, double b, double t) noexcept { return a + (b - a) * t; }

[[nodiscard]] double ValueNoise2D(std::uint64_t seed, double x, double z) noexcept {
    const auto ix = static_cast<std::int64_t>(std::floor(x));
    const auto iz = static_cast<std::int64_t>(std::floor(z));
    const double fx = SmoothStep(x - static_cast<double>(ix));
    const double fz = SmoothStep(z - static_cast<double>(iz));
    return Lerp(
        Lerp(UnitRand2D(seed, ix, iz), UnitRand2D(seed, ix + 1, iz), fx),
        Lerp(UnitRand2D(seed, ix, iz + 1), UnitRand2D(seed, ix + 1, iz + 1), fx),
        fz);
}

[[nodiscard]] double ValueNoise3D(std::uint64_t seed, double x, double y, double z) noexcept {
    const auto ix = static_cast<std::int64_t>(std::floor(x));
    const auto iy = static_cast<std::int64_t>(std::floor(y));
    const auto iz = static_cast<std::int64_t>(std::floor(z));
    const double fx = SmoothStep(x - static_cast<double>(ix));
    const double fy = SmoothStep(y - static_cast<double>(iy));
    const double fz = SmoothStep(z - static_cast<double>(iz));
    const double x00 = Lerp(UnitRand3D(seed, ix, iy, iz), UnitRand3D(seed, ix + 1, iy, iz), fx);
    const double x10 = Lerp(UnitRand3D(seed, ix, iy + 1, iz), UnitRand3D(seed, ix + 1, iy + 1, iz), fx);
    const double x01 = Lerp(UnitRand3D(seed, ix, iy, iz + 1), UnitRand3D(seed, ix + 1, iy, iz + 1), fx);
    const double x11 = Lerp(UnitRand3D(seed, ix, iy + 1, iz + 1), UnitRand3D(seed, ix + 1, iy + 1, iz + 1), fx);
    return Lerp(Lerp(x00, x10, fy), Lerp(x01, x11, fy), fz);
}

[[nodiscard]] double Fbm2D(std::uint64_t seed, double x, double z, int octaves = 4) noexcept {
    double sum = 0.0, amp = 0.5, freq = 1.0, norm = 0.0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * ValueNoise2D(seed + static_cast<std::uint64_t>(i) * 97ULL, x * freq, z * freq);
        norm += amp;
        amp *= 0.5;
        freq *= 2.02;
    }
    return norm > 0.0 ? (sum / norm) : 0.0;
}

[[nodiscard]] double Fbm3D(std::uint64_t seed, double x, double y, double z, int octaves = 3) noexcept {
    double sum = 0.0, amp = 0.5, freq = 1.0, norm = 0.0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * ValueNoise3D(seed + static_cast<std::uint64_t>(i) * 131ULL, x * freq, y * freq, z * freq);
        norm += amp;
        amp *= 0.5;
        freq *= 2.03;
    }
    return norm > 0.0 ? (sum / norm) : 0.0;
}

[[nodiscard]] std::uint64_t PackCoordKey(std::int32_t cx, std::int32_t cy, std::int32_t cz) noexcept {
    const std::uint64_t ux = static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) & 0x1FFFFFULL;
    const std::uint64_t uy = static_cast<std::uint64_t>(static_cast<std::uint32_t>(cy)) & 0x1FFFFFULL;
    const std::uint64_t uz = static_cast<std::uint64_t>(static_cast<std::uint32_t>(cz)) & 0x1FFFFFULL;
    return (ux << 42) | (uy << 21) | uz;
}

[[nodiscard]] core::Value MakeInt(std::int64_t v) {
    std::string norm;
    (void)core::NormalizeNumber(std::to_string(v), norm);
    return core::Value(core::Decimal{std::move(norm)});
}

[[nodiscard]] core::Value MakeReal(double v) {
    if (!std::isfinite(v)) v = 0.0;
    char buf[64]{};
    const auto conv = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 4);
    if (conv.ec != std::errc{}) return MakeInt(0);
    std::string norm;
    if (core::NormalizeNumber(std::string_view(buf, static_cast<std::size_t>(conv.ptr - buf)), norm) != core::ValueError::NONE) {
        return MakeInt(0);
    }
    return core::Value(core::Decimal{std::move(norm)});
}

} // namespace

GenericTerrainGenerator::GenericTerrainGenerator(
    GenericContentCatalog catalog,
    std::string seed_text,
    std::uint64_t seed_u64,
    std::int32_t world_w,
    std::int32_t world_h
) noexcept
    : cat_(std::move(catalog)),
      seed_text_(std::move(seed_text)),
      seed_(seed_u64 ? seed_u64 : HashSeedText(seed_text_)),
      world_w_(world_w > 0 ? world_w : cat_.default_width),
      world_h_(world_h > 0 ? world_h : cat_.default_height) {}

const GenericBiomeDef* GenericTerrainGenerator::SelectBiome3D(std::int32_t wx, std::int32_t wz) const noexcept {
    if (cat_.biomes.empty()) return nullptr;
    const double temp = Fbm2D(seed_ ^ 0x1111ULL, static_cast<double>(wx) * 0.0045, static_cast<double>(wz) * 0.0045, 3);
    const double moist = Fbm2D(seed_ ^ 0x2222ULL, static_cast<double>(wx) * 0.0045, static_cast<double>(wz) * 0.0045, 3);
    const double elev = Fbm2D(seed_ ^ 0x3333ULL, static_cast<double>(wx) * 0.007, static_cast<double>(wz) * 0.007, 4);
    for (const auto& b : cat_.biomes) {
        if (elev >= b.elev_min && temp >= b.temp_min && temp <= b.temp_max &&
            moist >= b.moist_min && moist <= b.moist_max) {
            return &b;
        }
    }
    return &cat_.biomes.back();
}

const GenericBiomeDef* GenericTerrainGenerator::SelectBiome2D(std::int32_t x) const noexcept {
    if (cat_.biomes.empty()) return nullptr;
    const double nx = static_cast<double>(x) / static_cast<double>((std::max)(1, world_w_));
    for (const auto& mod : cat_.seed_modifiers) {
        if (!mod.seed_text.empty() && seed_text_ == mod.seed_text &&
            !mod.force_biome.empty() && nx >= mod.force_biome_min_x_frac) {
            for (const auto& b : cat_.biomes) {
                if (b.id == mod.force_biome) return &b;
            }
        }
    }
    for (const auto& b : cat_.biomes) {
        if (nx >= b.min_x_frac && nx < b.max_x_frac) return &b;
    }
    return &cat_.biomes.back();
}

std::string GenericTerrainGenerator::BiomeAt3D(std::int32_t wx, std::int32_t wz) const noexcept {
    const auto* b = SelectBiome3D(wx, wz);
    return b ? b->id : "default";
}

std::int32_t GenericTerrainGenerator::SurfaceHeight3D(std::int32_t wx, std::int32_t wz) const noexcept {
    return SurfaceForBiome(wx, wz, SelectBiome3D(wx, wz));
}

std::int32_t GenericTerrainGenerator::SurfaceForBiome(std::int32_t wx, std::int32_t wz, const GenericBiomeDef* b) const noexcept {
    const double base = Fbm2D(seed_ ^ 0x4444ULL, static_cast<double>(wx) * 0.011, static_cast<double>(wz) * 0.011, 4);
    const double detail = Fbm2D(seed_ ^ 0x5555ULL, static_cast<double>(wx) * 0.04, static_cast<double>(wz) * 0.04, 2);
    double h = static_cast<double>(cat_.sea_level - 2) + base * 22.0 + detail * 6.0 + (b ? b->height_offset : 0.0);
    const std::int32_t max_h = (std::max)(12, cat_.chunk_sy - 18);
    return std::clamp(static_cast<std::int32_t>(std::round(h)), 8, max_h);
}

std::string GenericTerrainGenerator::BiomeAt2D(std::int32_t x) const noexcept {
    const auto* b = SelectBiome2D(x);
    return b ? b->id : "default";
}

std::int32_t GenericTerrainGenerator::SurfaceY2D(std::int32_t x) const noexcept {
    const double base_y = static_cast<double>(world_h_) * 0.28;
    const double n = Fbm2D(seed_ ^ 0x51A1ULL, static_cast<double>(x) * 0.025, 0.5, 4);
    std::int32_t sy = static_cast<std::int32_t>(std::round(base_y + (n - 0.5) * 18.0));
    if (std::abs(x - world_w_ / 2) <= 12) sy = static_cast<std::int32_t>(std::round(base_y));
    return std::clamp(sy, 24, (std::max)(25, world_h_ / 2));
}

bool GenericTerrainGenerator::IsExcludedFromTrees3D(std::int32_t tx, std::int32_t tz) const noexcept {
    for (const auto& st : cat_.structure_templates) {
        if (st.exclude_trees_pad <= 0) continue;
        if (tx >= st.anchor_x + st.min_dx - st.exclude_trees_pad &&
            tx <= st.anchor_x + st.max_dx + st.exclude_trees_pad &&
            tz >= st.anchor_z + st.min_dz - st.exclude_trees_pad &&
            tz <= st.anchor_z + st.max_dz + st.exclude_trees_pad) {
            return true;
        }
    }
    return false;
}

std::array<std::int32_t, 3> GenericTerrainGenerator::StructureAnchor(const GenericStructureTemplateDef& st) const noexcept {
    if (cat_.dimensions == 3)
        return {st.anchor_x, st.anchor_mode == "fixed_surface" ? SurfaceHeight3D(st.anchor_x, st.anchor_z) : st.anchor_y, st.anchor_z};
    std::int32_t ax = st.anchor_x, ay = st.anchor_y;
    if (st.anchor_mode == "spawn_offset_surface") {
        ax = world_w_ / 2 + st.anchor_x;
        ay = SurfaceY2D(world_w_ / 2) + st.anchor_y;
    } else if (st.anchor_mode == "world_frac") {
        ax = (world_w_ * st.anchor_x_num) / (std::max)(1, st.anchor_x_den);
        ay = (world_h_ * st.anchor_y_num) / (std::max)(1, st.anchor_y_den);
    } else if (st.anchor_mode == "world_frac_fixed_y") {
        if (!st.alt_seed_text.empty() && seed_text_ == st.alt_seed_text) {
            ax = (world_w_ * st.alt_anchor_x_num) / (std::max)(1, st.alt_anchor_x_den);
        } else {
            ax = (world_w_ * st.anchor_x_num) / (std::max)(1, st.anchor_x_den);
        }
        ay = st.anchor_y;
    }
    return {ax, ay, 0};
}

std::uint16_t GenericTerrainGenerator::SampleLight(const GenericCellSample& sample) const noexcept {
    const auto* cell = cat_.FindCell(sample.fg_cell);
    if (cell && (cell->light_r || cell->light_g || cell->light_b))
        return driver::PackBlockLight({cell->light_r, cell->light_g, cell->light_b});
    return sample.light_level;
}

bool GenericTerrainGenerator::EvaluateStructure3D(
    std::int32_t wx, std::int32_t wy, std::int32_t wz, GenericCellSample& out
) const noexcept {
    for (const auto& st : cat_.structure_templates) {
        const std::int32_t dx = wx - st.anchor_x;
        const std::int32_t dz = wz - st.anchor_z;
        if (dx < st.min_dx || dx > st.max_dx || dz < st.min_dz || dz > st.max_dz) continue;
        const std::int32_t ay = (st.anchor_mode == "fixed_surface") ? SurfaceHeight3D(st.anchor_x, st.anchor_z) : st.anchor_y;
        const std::int32_t dy = wy - ay;
        if (dy < st.min_dy || dy > st.max_dy) continue;
        for (const auto& sc : st.cells) {
            if (sc.dx == dx && sc.dy == dy && sc.dz == dz) {
                out.fg_cell = sc.clear_cell ? 0u : sc.fg_cell;
                if (sc.wall != 0) out.wall = sc.wall;
                if (sc.fluid_type != 0) { out.fluid_type = sc.fluid_type; out.fluid_level = sc.fluid_level; }
                if (sc.light_level != 0) out.light_level = sc.light_level;
                return true;
            }
        }
        if (dy == st.min_dy && st.floor_cell != 0) { out.fg_cell = st.floor_cell; return true; }
        const bool edge = (dx == st.min_dx || dx == st.max_dx || dz == st.min_dz || dz == st.max_dz);
        if (dy == st.max_dy && edge && st.roof_edge_cell != 0) { out.fg_cell = st.roof_edge_cell; return true; }
        if (edge && dy > st.min_dy && dy < st.max_dy) {
            if (st.window_cell != 0 && dy == st.window_dy && (dx == 0 || dz == 0)) out.fg_cell = st.window_cell;
            else if (st.wall_cell != 0) out.fg_cell = st.wall_cell;
            return true;
        }
        return true;
    }
    return false;
}

bool GenericTerrainGenerator::EvaluateStructure2D(
    std::int32_t x, std::int32_t y,
    bool above_surface_only, GenericCellSample& out
) const noexcept {
    for (const auto& st : cat_.structure_templates) {
        const bool is_surf_or_sky = (st.anchor_mode == "spawn_offset_surface" || st.anchor_mode == "world_frac_fixed_y");
        if (above_surface_only != is_surf_or_sky) continue;
        const auto anchor = StructureAnchor(st);
        const auto ax = anchor[0], ay = anchor[1];
        const std::int32_t dx = x - ax, dy = y - ay;
        if (dx < st.min_dx || dx > st.max_dx || dy < st.min_dy || dy > st.max_dy) continue;
        if (st.shape == "ellipsoid_island") {
            const double rx = static_cast<double>((std::max)(1, st.max_dx));
            const double ry = static_cast<double>((std::max)(1, st.max_dy));
            const double nx = static_cast<double>(dx) / rx, ny = static_cast<double>(dy) / ry;
            if (dy >= 0 && (nx * nx + ny * ny <= 1.0)) {
                out.fg_cell = (dy == 0) ? st.surface_cell : (dy <= 1 ? st.subsurface_cell : st.deep_cell);
                if (dy > 0 && st.interior_wall != 0) out.wall = st.interior_wall;
                return true;
            }
            for (const auto& sc : st.cells) {
                if (sc.dx == dx && sc.dy == dy) {
                    out.fg_cell = sc.clear_cell ? 0u : sc.fg_cell;
                    if (sc.wall != 0) out.wall = sc.wall;
                    if (sc.light_level != 0) out.light_level = sc.light_level;
                    return true;
                }
            }
            continue;
        }
        if (st.interior_wall != 0 &&
            (st.fill_wall_edges || (dx > st.min_dx && dx < st.max_dx && dy > st.min_dy && dy < st.max_dy))) {
            out.wall = st.interior_wall;
        }
        for (const auto& sc : st.cells) {
            if (sc.dx == dx && sc.dy == dy) {
                out.fg_cell = sc.clear_cell ? 0u : sc.fg_cell;
                if (sc.wall != 0) out.wall = sc.wall;
                if (sc.fluid_type != 0) { out.fluid_type = sc.fluid_type; out.fluid_level = sc.fluid_level; }
                if (sc.light_level != 0) out.light_level = sc.light_level;
                return true;
            }
        }
        if (st.shape == "pocket") {
            if ((dy == st.max_dy && st.floor_cell != 0) || ((dx == st.min_dx || dx == st.max_dx) && st.wall_cell != 0)) {
                out.fg_cell = (dy == st.max_dy && st.floor_cell != 0) ? st.floor_cell : st.wall_cell;
                return true;
            }
            if (st.fill_fluid_type != 0 && dy >= st.fill_fluid_min_dy) {
                out.fluid_type = st.fill_fluid_type;
                out.fluid_level = st.fill_fluid_level;
                out.light_level = st.fill_fluid_light;
            }
            return true;
        }
        if (dy == st.max_dy && st.floor_cell != 0) { out.fg_cell = st.floor_cell; return true; }
        if (dy == st.min_dy && st.ceiling_cell != 0) { out.fg_cell = st.ceiling_cell; return true; }
        if ((dx == st.min_dx || dx == st.max_dx) && st.wall_cell != 0) { out.fg_cell = st.wall_cell; return true; }
        return true;
    }
    return false;
}

bool GenericTerrainGenerator::EvaluateStratum2D(
    std::int32_t x, std::int32_t y, std::int32_t spawn_x, GenericCellSample& out
) const noexcept {
    for (const auto& sb : cat_.stratum_bands) {
        const std::int32_t band_y = world_h_ - (world_h_ / (std::max)(1, sb.start_y_from_bottom_div));
        if (y < band_y) continue;
        if (y >= world_h_ - sb.floor_band_depth) {
            if (y < world_h_ - sb.lava_bottom_from_bottom && std::abs(x - spawn_x) < sb.bridge_half_span) {
                if (sb.bridge_cell != 0 && y == world_h_ - sb.bridge_y_from_bottom && (x % (std::max)(1, sb.bridge_step) == 0)) {
                    out.fg_cell = sb.bridge_cell;
                    return true;
                }
                out.wall = sb.wall_id;
                if (sb.fluid_type != 0 && y >= world_h_ - sb.lava_top_from_bottom) {
                    out.fluid_type = sb.fluid_type;
                    out.fluid_level = sb.fluid_level;
                    out.light_level = sb.fluid_light;
                }
                return true;
            }
            out.fg_cell = (sb.ore_cell != 0 && (HashCoords2D(seed_ ^ 0xBEEFULL, x, y) % (std::max)(1u, sb.ore_floor_mod) == 0u))
                ? sb.ore_cell : sb.filler_cell;
            out.wall = sb.wall_id;
            return true;
        }
        out.wall = sb.wall_id;
        if (sb.altar_cell != 0 && y == band_y + sb.altar_dy && x == spawn_x) {
            out.fg_cell = sb.altar_cell;
            out.light_level = sb.altar_light;
            return true;
        }
        const double cave = Fbm2D(seed_ ^ 0x9991ULL, static_cast<double>(x) * 0.08, static_cast<double>(y) * 0.09, 3);
        if (cave > 0.48) return true;
        out.fg_cell = (sb.ore_cell != 0 && (HashCoords2D(seed_, x, y) % (std::max)(1u, sb.ore_cave_mod) == 0u))
            ? sb.ore_cell : sb.filler_cell;
        return true;
    }
    return false;
}

GenericCellSample GenericTerrainGenerator::SampleAt(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept {
    return SampleCell(x, y, z, nullptr);
}

GenericCellSample GenericTerrainGenerator::SampleCell(std::int32_t x, std::int32_t y, std::int32_t z, const TerrainColumn* column) const noexcept {
    GenericCellSample s{};
    if (cat_.dimensions == 0) return s;

    // Flat grid custom spatial profile
    if (cat_.generator_profile == "flat_grid") {
        if (y == 0 && cat_.bedrock_cell != 0) s.fg_cell = cat_.bedrock_cell;
        else if (y > 0 && y <= cat_.sea_level && cat_.default_stone_cell != 0) s.fg_cell = cat_.default_stone_cell;
        return s;
    }

    if (cat_.dimensions == 3) {
        if (y < 0 || y >= cat_.chunk_sy) return s;
        if (cat_.bedrock_cell != 0 && (y <= 1 || (y == 2 && (HashCoords3D(seed_, x, y, z) & 1u) == 0u))) {
            s.fg_cell = cat_.bedrock_cell;
            return s;
        }
        if (EvaluateStructure3D(x, y, z, s)) return s;

        const auto* biome = column ? column->biome : SelectBiome3D(x, z);
        const std::int32_t surf = column ? column->surface : SurfaceForBiome(x, z, biome);
        if (y > surf) {
            if (y <= cat_.sea_level) {
                if (biome && biome->freeze_sea_surface && y == cat_.sea_level && cat_.ice_cell != 0) {
                    s.fg_cell = cat_.ice_cell;
                } else if (cat_.water_cell != 0) {
                    s.fg_cell = cat_.water_cell;
                    s.fluid_type = 1;
                    s.fluid_level = 255;
                }
                return s;
            }
            if (biome && y == surf + 1 && surf >= cat_.sea_level) {
                const auto r = HashCoords2D(seed_ ^ 0x6666ULL, x, z) % 100u;
                if (biome->flora_primary_cell != 0 && r < 2u) s.fg_cell = biome->flora_primary_cell;
                else if (biome->flora_secondary_cell != 0 && r < 4u) s.fg_cell = biome->flora_secondary_cell;
                else if (biome->flora_grass_cell != 0 && r < 12u) s.fg_cell = biome->flora_grass_cell;
                if (s.fg_cell != 0) return s;
            }
            const std::int32_t tx = (x >= 0 ? (x / 6) : ((x - 5) / 6)) * 6 + 3;
            const std::int32_t tz = (z >= 0 ? (z / 6) : ((z - 5) / 6)) * 6 + 3;
            if (std::abs(x - tx) <= 2 && std::abs(z - tz) <= 2 && !IsExcludedFromTrees3D(tx, tz)) {
                const auto* tb = column ? column->tree_biome : SelectBiome3D(tx, tz);
                const std::int32_t t_surf = column ? column->tree_surface : SurfaceForBiome(tx, tz, tb);
                if (tb && tb->tree_chance_mod > 0 && tb->tree_trunk_cell != 0 && t_surf > cat_.sea_level &&
                    (HashCoords2D(seed_ ^ 0x7777ULL, tx, tz) % tb->tree_chance_mod) == 0u) {
                    const std::int32_t th = 4 + static_cast<std::int32_t>(HashCoords2D(seed_ ^ 0x8888ULL, tx, tz) % 2u);
                    const std::uint16_t trunk = (tb->tree_alt_trunk_cell != 0 && (HashCoords2D(seed_ ^ 0x9999ULL, tx, tz) & 1u))
                        ? tb->tree_alt_trunk_cell : tb->tree_trunk_cell;
                    const std::int32_t dx = std::abs(x - tx), dz = std::abs(z - tz);
                    if (dx == 0 && dz == 0 && y > t_surf && y <= t_surf + th) {
                        s.fg_cell = trunk;
                        return s;
                    }
                    if (tb->tree_leaves_cell != 0 && y >= t_surf + th - 1 && y <= t_surf + th + 2) {
                        const std::int32_t rad = (y == t_surf + th + 2) ? 1 : 2;
                        if (dx <= rad && dz <= rad && !(dx == 2 && dz == 2 && y == t_surf + th + 1)) {
                            s.fg_cell = tb->tree_leaves_cell;
                        }
                    }
                }
            }
            return s;
        }
        if (y < surf - 2 && y > 3) {
            const double cave = Fbm3D(seed_ ^ 0xAAAAULL, static_cast<double>(x) * 0.065,
                                      static_cast<double>(y) * 0.075, static_cast<double>(z) * 0.065, 3);
            if (cave > cat_.cave_threshold) {
                if (y <= cat_.cave_lava_max_y && cat_.lava_cell != 0) {
                    s.fg_cell = cat_.lava_cell;
                    s.fluid_type = 2;
                    s.fluid_level = 255;
                    s.light_level = 15;
                }
                return s;
            }
        }
        if (y == surf) {
            if (surf < cat_.sea_level && cat_.beach_primary_cell != 0) {
                s.fg_cell = (cat_.beach_secondary_cell != 0 && (HashCoords2D(seed_, x, z) & 3u) == 0u)
                    ? cat_.beach_secondary_cell : cat_.beach_primary_cell;
            } else if (biome) {
                if (biome->rare_surface_cell != 0 && biome->rare_surface_mod > 0 &&
                    (HashCoords2D(seed_, x, z) % biome->rare_surface_mod) == 0u) {
                    s.fg_cell = biome->rare_surface_cell;
                } else {
                    s.fg_cell = biome->surface_cell;
                }
            }
            return s;
        }
        if (y >= surf - 3) {
            if (biome) {
                s.fg_cell = (y < surf - 1 && biome->deep_subsurface_cell != 0)
                    ? biome->deep_subsurface_cell : biome->subsurface_cell;
            }
            return s;
        }
        auto ore_roll = HashCoords3D(seed_ ^ 0xCCCCULL, x, y, z) % 1000u;
        for (const auto& ore : cat_.ores) {
            if (y < ore.min_y || y > ore.max_y) continue;
            if (ore_roll < ore.chance_per_1000) {
                s.fg_cell = ore.cell_id;
                s.light_level = ore.light_level;
                return s;
            }
            ore_roll -= ore.chance_per_1000;
        }
        s.fg_cell = biome && biome->stone_cell != 0 ? biome->stone_cell : cat_.default_stone_cell;
        return s;
    }

    // 2D strata world (y increases downward)
    if (x < 0 || x >= world_w_ || y < 0 || y >= world_h_) return s;
    const std::int32_t spawn_x = world_w_ / 2;
    if (EvaluateStructure2D(x, y, true, s)) return s;
    const std::int32_t sy = SurfaceY2D(x);
    const auto* biome = SelectBiome2D(x);
    if (y < sy) {
        if (biome && biome->tree_trunk_cell != 0 && std::abs(x - spawn_x) > 16 &&
            biome->tree_chance_mod > 0 && (x % static_cast<std::int32_t>(biome->tree_chance_mod) == 0)) {
            const std::int32_t th = 4 + static_cast<std::int32_t>(HashCoords2D(seed_, x, 1) % 3u);
            if (y >= sy - th && y < sy) { s.fg_cell = biome->tree_trunk_cell; return s; }
            if (biome->tree_leaves_cell != 0 && y >= sy - th - 2 && y < sy - th) { s.fg_cell = biome->tree_leaves_cell; return s; }
        }
        return s;
    }
    if (EvaluateStratum2D(x, y, spawn_x, s)) return s;
    if (EvaluateStructure2D(x, y, false, s)) return s;

    double cave_thresh = cat_.cave_threshold;
    for (const auto& mod : cat_.seed_modifiers) {
        if (!mod.seed_text.empty() && seed_text_ == mod.seed_text && mod.cave_threshold_override > 0.0) {
            cave_thresh = mod.cave_threshold_override;
        }
    }
    const double cave = Fbm2D(seed_ ^ 0xCAFEULL, static_cast<double>(x) * 0.09, static_cast<double>(y) * 0.10, 3);
    if (y > sy + 3 && cave > cave_thresh) {
        s.wall = biome ? biome->deep_wall_id : 2;
        if (cat_.cavern_bonus_cell != 0 && cat_.cavern_bonus_mod > 0 &&
            y > (world_h_ * 3) / 5 && (HashCoords2D(seed_ ^ 0x7711ULL, x, y) % cat_.cavern_bonus_mod == 0u)) {
            s.fg_cell = cat_.cavern_bonus_cell;
            s.light_level = cat_.cavern_bonus_light;
        } else if (biome && biome->cave_fluid_type != 0 && biome->cave_fluid_mod > 0 &&
                   (HashCoords2D(seed_ ^ 0x3322ULL, x, y) % biome->cave_fluid_mod == 0u)) {
            s.fluid_type = biome->cave_fluid_type;
            s.fluid_level = biome->cave_fluid_level;
        }
        return s;
    }
    if (y == sy) {
        s.fg_cell = biome ? biome->surface_cell : 1;
        return s;
    }
    if (y <= sy + 4) {
        s.wall = biome ? biome->wall_id : 1;
        s.fg_cell = biome ? biome->subsurface_cell : 1;
        return s;
    }
    s.wall = biome ? biome->deep_wall_id : 2;
    const double y_frac = static_cast<double>(y) / static_cast<double>((std::max)(1, world_h_));
    auto ore_roll = HashCoords2D(seed_ ^ 0xABCDULL, x, y) % 1000u;
    for (const auto& ore : cat_.ores) {
        // A zero absolute ceiling leaves the depth controlled by the world's fractional bands.
        if (y_frac < ore.min_y_frac || y_frac > ore.max_y_frac || y < ore.min_y ||
            (ore.max_y > 0 && y > ore.max_y)) continue;
        if (ore_roll < ore.chance_per_1000) {
            s.fg_cell = ore.cell_id;
            s.light_level = ore.light_level;
            return s;
        }
        ore_roll -= ore.chance_per_1000;
    }
    s.fg_cell = biome && biome->stone_cell != 0 ? biome->stone_cell : cat_.default_stone_cell;
    return s;
}

std::string GenericTerrainGenerator::ComputeSeedDigest(std::int32_t radius_or_step) const {
    if (cat_.dimensions == 3) {
        const std::int32_t rad = (std::max)(1, radius_or_step);
        std::string payload = cat_.catalog_id + "|" + std::to_string(seed_) + "|";
        for (std::int32_t cx = -rad; cx <= rad; ++cx) {
            for (std::int32_t cz = -rad; cz <= rad; ++cz) {
                std::uint64_t h = 14695981039346656037ULL;
                for (std::int32_t wy = 0; wy < cat_.chunk_sy; wy += 2) {
                    for (std::int32_t lz = 0; lz < cat_.chunk_sz; lz += 2) {
                        for (std::int32_t lx = 0; lx < cat_.chunk_sx; lx += 2) {
                            const auto smp = SampleAt(cx * cat_.chunk_sx + lx, wy, cz * cat_.chunk_sz + lz);
                            h ^= smp.fg_cell;
                            h *= 1099511628211ULL;
                        }
                    }
                }
                payload += std::to_string(cx) + "," + std::to_string(cz) + ":" + std::to_string(h) + ";";
            }
        }
        return core::Sha256::HashPrefixedHex(payload);
    }
    const std::int32_t step = (std::max)(2, radius_or_step * 2);
    std::uint64_t h = 14695981039346656037ULL;
    for (std::int32_t y = 0; y < world_h_; y += step) {
        for (std::int32_t x = 0; x < world_w_; x += step) {
            const auto smp = SampleAt(x, y, 0);
            h ^= (static_cast<std::uint64_t>(smp.fg_cell) << 16) ^ (static_cast<std::uint64_t>(smp.wall) << 8) ^ smp.fluid_type;
            h *= 1099511628211ULL;
        }
    }
    return core::Sha256::HashPrefixedHex(cat_.catalog_id + "|" + seed_text_ + "|" + std::to_string(h));
}

void GenericTerrainGenerator::PopulatePartition(
    driver::SpatialPartitionCoord3D coord,
    driver::SpatialPartitionRecord& rec,
    std::int32_t sx, std::int32_t sy, std::int32_t sz
) const {
    if (cat_.dimensions == 3) {
        for (std::int32_t lz = 0; lz < sz; ++lz) {
            const std::int32_t wz = coord.cz * sz + lz;
            for (std::int32_t lx = 0; lx < sx; ++lx) {
                const std::int32_t wx = coord.cx * sx + lx;
                const auto tx = (wx >= 0 ? wx / 6 : (wx - 5) / 6) * 6 + 3;
                const auto tz = (wz >= 0 ? wz / 6 : (wz - 5) / 6) * 6 + 3;
                const auto* biome = SelectBiome3D(wx, wz);
                const auto* tree_biome = SelectBiome3D(tx, tz);
                const TerrainColumn column{biome, SurfaceForBiome(wx, wz, biome), tree_biome, SurfaceForBiome(tx, tz, tree_biome)};
                for (std::int32_t ly = 0; ly < sy; ++ly) {
                    const std::int32_t wy = coord.cy * sy + ly;
                    const auto smp = SampleCell(wx, wy, wz, &column);
                    const std::size_t idx = (static_cast<std::size_t>(lz) * static_cast<std::size_t>(sy) +
                                             static_cast<std::size_t>(ly)) * static_cast<std::size_t>(sx) +
                                            static_cast<std::size_t>(lx);
                    if (smp.fg_cell != 0) rec.layers[0].Set(idx, smp.fg_cell);
                    if (smp.wall != 0) rec.layers[1].Set(idx, smp.wall);
                    if (smp.fluid_type != 0 && smp.fluid_level != 0) {
                        rec.layers[2].Set(idx, driver::PackFluidCell(smp.fluid_type, smp.fluid_level));
                    }
                    if (const auto light = SampleLight(smp)) {
                        rec.layers[3].Set(idx, driver::PackSignalLight(0, 0, light));
                    }
                }
            }
        }
    } else if (cat_.dimensions == 2) {
        for (std::int32_t lx = 0; lx < sx; ++lx) {
            const std::int32_t wx = coord.cx * sx + lx;
            for (std::int32_t ly = 0; ly < sy; ++ly) {
                const std::int32_t wy = coord.cy * sy + ly;
                const auto smp = SampleAt(wx, wy, 0);
                const std::size_t idx = static_cast<std::size_t>(ly) * static_cast<std::size_t>(sx) +
                                        static_cast<std::size_t>(lx);
                if (smp.fg_cell != 0) rec.layers[0].Set(idx, smp.fg_cell);
                if (smp.wall != 0) rec.layers[1].Set(idx, smp.wall);
                if (smp.fluid_type != 0 && smp.fluid_level != 0) {
                    rec.layers[2].Set(idx, driver::PackFluidCell(smp.fluid_type, smp.fluid_level));
                }
                if (const auto light = SampleLight(smp)) {
                    rec.layers[3].Set(idx, driver::PackSignalLight(0, 0, light));
                }
            }
        }
    }
}

GenericSpatialProjectionAdapter::GenericSpatialProjectionAdapter(
    std::shared_ptr<const GenericContentCatalog> catalog,
    std::shared_ptr<const GenericTerrainGenerator> generator
) : cat_(std::move(catalog)), gen_(std::move(generator)) {
    if (cat_ && cat_->dimensions > 0) {
        const std::int32_t sx = (std::max)(1, cat_->chunk_sx);
        const std::int32_t sy = (std::max)(1, cat_->chunk_sy);
        const std::int32_t sz = cat_->dimensions == 3 ? (std::max)(1, cat_->chunk_sz) : 1;
        static_cast<void>(field_.TryConfigureDimensions(sx, sy, sz));
        auto gen_copy = gen_;
        field_.SetGenerator([gen_copy, sx, sy, sz](driver::SpatialPartitionCoord3D coord, driver::SpatialPartitionRecord& rec) {
            if (gen_copy) gen_copy->PopulatePartition(coord, rec, sx, sy, sz);
        });
    }
}

std::array<std::int32_t, 3> GenericSpatialProjectionAdapter::PartitionSize() const noexcept {
    if (!cat_ || cat_->dimensions == 0) return {0, 0, 0};
    return {field_.PartitionSizeX(), field_.PartitionSizeY(), field_.Is3D() ? field_.PartitionSizeZ() : 1};
}

std::array<std::int32_t, 3> GenericSpatialProjectionAdapter::PartitionCoordForPos(double x, double y, double z) const noexcept {
    if (!cat_ || cat_->dimensions == 0) return {0, 0, 0};
    const auto ix = static_cast<std::int32_t>(std::floor(x));
    const auto iy = static_cast<std::int32_t>(std::floor(y));
    const auto iz = cat_->dimensions == 3 ? static_cast<std::int32_t>(std::floor(z)) : 0;
    const auto coord = field_.WorldToPartition(ix, iy, iz);
    return {coord.cx, coord.cy, coord.cz};
}

void GenericSpatialProjectionAdapter::SyncFromSnapshot(const kernel::WorldSnapshot& snap) {
    if (!cat_ || cat_->dimensions == 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t cells_per = field_.CellsPerPartition();

    std::unordered_set<std::uint64_t> present_chunks;
    bool changed = false, reset = false;
    auto sync_pass = [&](bool force_decode) {
        for (const auto& [pid, est] : snap.entities) {
            (void)pid;
            const auto tag_it = est.fields.find(GenericWorldFields::kClassTag);
            if (tag_it == est.fields.end() || tag_it->second.Kind() != kernel::PropertyValueKind::TEXT) continue;
            if (std::get<std::string>(tag_it->second.StorageValue()) != "chunk") continue;
            auto read_i = [&](std::uint32_t fid) -> std::int64_t {
                const auto it = est.fields.find(fid);
                if (it == est.fields.end()) return 0;
                if (const auto* s = std::get_if<core::i64>(&it->second.StorageValue())) return *s;
                return 0;
            };
            const auto cx = static_cast<std::int32_t>(read_i(GenericWorldFields::kChunkCx));
            const auto cy = static_cast<std::int32_t>(read_i(GenericWorldFields::kChunkCy));
            const auto cz = static_cast<std::int32_t>(read_i(GenericWorldFields::kChunkCz));
            const std::int64_t rev = read_i(GenericWorldFields::kChunkRev);
            const std::uint64_t ckey = PackCoordKey(cx, cy, cz);
            present_chunks.insert(ckey);
            const auto bit = est.fields.find(GenericWorldFields::kChunkBlobB64);
            if (bit == est.fields.end() || bit->second.Kind() != kernel::PropertyValueKind::TEXT) continue;
            const auto& encoded = std::get<std::string>(bit->second.StorageValue());
            const auto prev = synced_chunks_.find(ckey);
            if (!force_decode && prev != synced_chunks_.end() && prev->second.revision == rev &&
                prev->second.encoded == encoded) continue;
            driver::SpatialPartitionRecord decoded;
            if (driver::DecodeSpatialPartitionBlobBase64(encoded, cells_per, decoded)) {
                decoded.coord = {cx, cy, cz};
                decoded.revision = static_cast<core::u64>((std::max<std::int64_t>)(1, rev));
                decoded.synced_runtime_revision = decoded.revision;
                auto& target = field_.EnsurePartition({cx, cy, cz});
                target = std::move(decoded);
                changed = true;
                if (prev == synced_chunks_.end() ? rev <= 1 : rev <= prev->second.revision) reset = true;
                synced_chunks_.insert_or_assign(ckey, SyncedChunk{rev, encoded});
                wlc4_cache_.erase(ckey);
            }
        }
    };

    sync_pass(false);

    // Handle time-travel rollback / checkpoint restore where previously synced chunk overrides disappeared
    bool rolled_back = false;
    for (const auto& [ckey, _] : synced_chunks_) {
        if (!present_chunks.contains(ckey)) {
            rolled_back = true;
            break;
        }
    }
    if (rolled_back) {
        field_.Clear();
        synced_chunks_.clear();
        wlc4_cache_.clear();
        changed = reset = true;
        sync_pass(true);
    }
    if (changed && partition_changes_ != 0) {
        ++partition_changes_;
        if (reset) last_partition_reset_ = partition_changes_;
    }
    // Sync legacy single-slot audio field into 256-slot ring if advanced.
    const kernel::PersistentIdentity world_pid{10};
    if (const auto seq_v = snap.ReadField(world_pid, GenericWorldFields::kAudioEventSeq)) {
        if (const auto* seq_i = std::get_if<core::i64>(&seq_v->StorageValue())) {
            const auto seq = static_cast<std::uint64_t>((std::max<std::int64_t>)(0, *seq_i));
            if (seq > audio_write_seq_) {
                ProjectedAudioEvent ev;
                ev.event_id = seq;
                ev.revision = snap.revision;
                if (const auto cue_v = snap.ReadField(world_pid, GenericWorldFields::kRecentAudioCue)) {
                    if (const auto* cs = std::get_if<std::string>(&cue_v->StorageValue())) ev.cue_kind = *cs;
                }
                auto read_r = [&](std::uint32_t fid) {
                    const auto rv = snap.ReadField(world_pid, fid);
                    if (rv && std::holds_alternative<core::f64>(rv->StorageValue())) return std::get<core::f64>(rv->StorageValue());
                    return 0.0;
                };
                ev.x = read_r(GenericWorldFields::kAudioX);
                ev.y = read_r(GenericWorldFields::kAudioY);
                ev.z = read_r(GenericWorldFields::kAudioZ);
                if (!ev.cue_kind.empty()) {
                    audio_ring_[seq & 255u] = std::move(ev);
                    audio_write_seq_ = seq;
                }
            }
        }
    }
}

SpatialCellQueryResult GenericSpatialProjectionAdapter::QueryCell(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept {
    SpatialCellQueryResult res{};
    if (!cat_ || cat_->dimensions == 0) return res;
    std::uint16_t cell_id = 0;
    std::uint32_t fluid_raw = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto [coord, lx, ly, lz, lin] = field_.Locate(x, y, cat_->dimensions == 3 ? z : 0);
        (void)lx; (void)ly; (void)lz;
        if (const auto* part = field_.FindPartition(coord)) {
            cell_id = static_cast<std::uint16_t>(part->layers[0].Get(lin));
            fluid_raw = part->layers[2].Get(lin);
        } else if (gen_) {
            const auto smp = gen_->SampleAt(x, y, z);
            cell_id = smp.fg_cell;
            fluid_raw = driver::PackFluidCell(smp.fluid_type, smp.fluid_level);
        }
    }
    if (const auto* def = cat_->FindCell(cell_id)) {
        res.solid = def->solid;
        res.platform = def->platform;
        res.climbable = def->climbable;
        res.fluid = def->liquid;
        res.hazardous = def->hazardous;
        res.hazard_damage = def->hazard_damage;
        if (def->fluid_type != 0) {
            res.fluid = true;
            res.fluid_type = def->fluid_type;
            res.fluid_level = 255;
        }
    }
    const auto ft = static_cast<std::uint8_t>((fluid_raw >> 8) & 0xFFu);
    const auto fl = static_cast<std::uint8_t>(fluid_raw & 0xFFu);
    if (ft != 0 && fl > 0) {
        res.fluid = true;
        res.fluid_type = ft;
        res.fluid_level = fl;
        if (ft == 2) { res.hazardous = true; if (res.hazard_damage == 0) res.hazard_damage = 4; }
    }
    return res;
}

bool GenericSpatialProjectionAdapter::CopySyncedPartition(driver::SpatialPartitionCoord3D coord,
        std::int64_t revision, std::string_view encoded, driver::SpatialPartitionRecord& out) const {
    std::lock_guard lock(mutex_);
    if (!partition_changes_) return false;
    const auto found = synced_chunks_.find(PackCoordKey(coord.cx, coord.cy, coord.cz));
    if (found == synced_chunks_.end() || found->second.revision != revision || found->second.encoded != encoded)
        return false;
    const auto* partition = field_.FindPartition(coord);
    if (!partition) return false;
    out = *partition;
    return true;
}

std::uint64_t GenericSpatialProjectionAdapter::PartitionRevisionIfLoaded(
    std::int32_t cx, std::int32_t cy, std::int32_t cz
) const noexcept {
    if (!cat_ || cat_->dimensions == 0) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::int32_t eff_cz = (cat_->dimensions == 3) ? cz : 0;
    if (const auto* part = field_.FindPartition({cx, cy, eff_cz})) {
        return (std::max<std::uint64_t>)(1u, part->revision);
    }
    return 0;
}

bool GenericSpatialProjectionAdapter::ExportPartitionWlc4(
    std::int32_t cx, std::int32_t cy, std::int32_t cz,
    std::uint64_t& out_part_rev,
    std::uint8_t& out_layer_mask,
    std::array<std::vector<core::u8>, 4>& out_layers
) const {
    if (!cat_ || cat_->dimensions == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::int32_t eff_cz = (cat_->dimensions == 3) ? cz : 0;
    auto& mutable_field = const_cast<driver::PartitionedSpatialField&>(field_);
    const auto& part = mutable_field.EnsurePartition({cx, cy, eff_cz});
    const std::uint64_t rev = (std::max<std::uint64_t>)(1u, part.revision);
    const std::uint64_t ckey = PackCoordKey(cx, cy, eff_cz);

    if (const auto cit = wlc4_cache_.find(ckey); cit != wlc4_cache_.end() && cit->second.revision == rev) {
        out_part_rev = rev;
        out_layer_mask = cit->second.layer_mask;
        out_layers = cit->second.layers;
        return true;
    }

    CachedPartitionWlc4 cached;
    cached.revision = rev;
    cached.layer_mask = 0;
    std::vector<core::u32> flat;
    for (std::size_t i = 0; i < 4; ++i) {
        if (part.layers[i].IsAllZero()) {
            cached.layers[i].clear();
            continue;
        }
        cached.layer_mask |= static_cast<std::uint8_t>(1u << i);
        part.layers[i].MaterializeFlat(flat);
        cached.layers[i].clear();
        static_cast<void>(driver::PartitionPaletteRleCodec::EncodePartition(flat, cached.layers[i]));
    }
    out_part_rev = cached.revision;
    out_layer_mask = cached.layer_mask;
    out_layers = cached.layers;
    wlc4_cache_[ckey] = std::move(cached);
    return true;
}

core::Value GenericSpatialProjectionAdapter::BuildManifestJson(
    std::string_view world_key,
    const kernel::WorldSnapshot& snap
) const {
    using core::Value;
    const auto ps = PartitionSize();
    const kernel::PersistentIdentity wpid{10};
    auto read_s = [&](std::uint32_t fid, std::string def = {}) {
        const auto v = snap.ReadField(wpid, fid);
        if (v && std::holds_alternative<std::string>(v->StorageValue())) return std::get<std::string>(v->StorageValue());
        return def;
    };
    auto read_r = [&](std::uint32_t fid, double def = 0.0) {
        const auto v = snap.ReadField(wpid, fid);
        if (v && std::holds_alternative<core::f64>(v->StorageValue())) return std::get<core::f64>(v->StorageValue());
        return def;
    };
    auto read_b = [&](std::uint32_t fid, bool def = false) {
        const auto v = snap.ReadField(wpid, fid);
        if (v && std::holds_alternative<bool>(v->StorageValue())) return std::get<bool>(v->StorageValue());
        return def;
    };

    const Value cat_val = cat_ ? cat_->ToValue() : Value(Value::Object{});
    return Value(Value::Object{
        {"schema", Value("worldloom.presentation-manifest/1")},
        {"world_key", Value(std::string(world_key))},
        {"display_name", Value(cat_ ? cat_->display_name : std::string(world_key))},
        {"renderer_kind", Value(cat_ ? cat_->renderer_kind : "generic_actor_view")},
        {"dimensions", MakeInt(cat_ ? cat_->dimensions : 0)},
        {"chunk_size", Value(Value::Array{MakeInt(ps[0]), MakeInt(ps[1]), MakeInt(ps[2])})},
        {"world_bounds", Value(Value::Array{
            MakeInt(gen_ ? gen_->Width() : 0),
            MakeInt(gen_ ? gen_->Height() : 0)})},
        {"revision", MakeInt(static_cast<std::int64_t>(snap.revision))},
        {"world_time", MakeInt(static_cast<std::int64_t>(snap.time))},
        {"rules", Value(Value::Object{
            {"gravity_scale", MakeReal(read_r(GenericWorldFields::kGravityScale, 1.0))},
            {"day_speed", MakeReal(read_r(GenericWorldFields::kDaySpeed, 1.0))},
            {"day_time", MakeReal(read_r(GenericWorldFields::kDayTime, 0.25))},
            {"weather", Value(read_s(GenericWorldFields::kWeather, "clear"))},
            {"fire_spread", Value(read_b(GenericWorldFields::kFireSpread, true))},
            {"mob_spawn", Value(read_b(GenericWorldFields::kMobSpawn, true))},
            {"pvp_enabled", Value(read_b(GenericWorldFields::kPvpEnabled, false))},
            {"awakened_mode", Value(read_b(GenericWorldFields::kAwakenedMode, false))},
        })},
        {"hud_schema", cat_ ? cat_->hud_schema : Value(Value::Object{})},
        {"controls_schema", cat_ ? cat_->controls_schema : Value(Value::Object{})},
        {"audio_cues", cat_ ? cat_->audio_cues : Value(Value::Object{})},
        {"portal_targets", cat_ ? cat_->portal_targets : Value(Value::Array{})},
        {"catalog", cat_val},
    });
}

void GenericSpatialProjectionAdapter::PushAudioEvent(ProjectedAudioEvent ev) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ev.event_id == 0) ev.event_id = ++audio_write_seq_;
    else if (ev.event_id > audio_write_seq_) audio_write_seq_ = ev.event_id;
    audio_ring_[ev.event_id & 255u] = std::move(ev);
}

std::vector<ProjectedAudioEvent> GenericSpatialProjectionAdapter::DrainAudioEventsAfter(
    std::uint64_t after_event_id
) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ProjectedAudioEvent> out;
    if (audio_write_seq_ <= after_event_id) return out;
    const std::uint64_t floor_id = audio_write_seq_ > 255u ? (audio_write_seq_ - 255u) : 1u;
    const std::uint64_t start_id = (std::max)(after_event_id + 1u, floor_id);
    for (std::uint64_t id = start_id; id <= audio_write_seq_; ++id) {
        const auto& ev = audio_ring_[id & 255u];
        if (ev.event_id == id && !ev.cue_kind.empty()) out.push_back(ev);
    }
    return out;
}

} // namespace worldloom::package::construction
