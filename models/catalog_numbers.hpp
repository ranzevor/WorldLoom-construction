#pragma once

#include <worldloom/core/json.hpp>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace worldloom::package::construction::numbers {
[[nodiscard]] inline std::optional<std::int64_t> ValToI64(const core::Value& val) {
    if (const auto* s = std::get_if<std::string>(&val.data)) {
        std::int64_t out = 0;
        const auto res = std::from_chars(s->data(), s->data() + s->size(), out);
        return (res.ec == std::errc{} && res.ptr == s->data() + s->size()) ? std::optional<std::int64_t>(out) : std::nullopt;
    }
    const auto* dec = std::get_if<core::Decimal>(&val.data);
    if (!dec) return std::nullopt;
    const auto epos = dec->text.find('e');
    if (epos == std::string::npos) {
        std::int64_t out = 0;
        const auto res = std::from_chars(dec->text.data(), dec->text.data() + dec->text.size(), out);
        return (res.ec == std::errc{} && res.ptr == dec->text.data() + dec->text.size()) ? std::optional<std::int64_t>(out) : std::nullopt;
    }
    int exp = 0;
    const auto eres = std::from_chars(dec->text.data() + epos + 1, dec->text.data() + dec->text.size(), exp);
    if (eres.ec != std::errc{} || eres.ptr != dec->text.data() + dec->text.size() || exp < 0 || exp > 15) return std::nullopt;
    std::string plain = dec->text.substr(0, epos);
    plain.append(static_cast<std::size_t>(exp), '0');
    std::int64_t out = 0;
    const auto res = std::from_chars(plain.data(), plain.data() + plain.size(), out);
    return (res.ec == std::errc{} && res.ptr == plain.data() + plain.size()) ? std::optional<std::int64_t>(out) : std::nullopt;
}

[[nodiscard]] inline std::int64_t ReadI64(const core::Value& obj, std::string_view key, std::int64_t def = 0) {
    const auto* m = core::Member(obj, key);
    if (!m) return def;
    return ValToI64(*m).value_or(def);
}

} // namespace worldloom::package::construction::numbers
