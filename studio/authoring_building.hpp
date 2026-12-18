#pragma once

#include <worldloom/core/value.hpp>

#include <string>

namespace worldloom::package::construction { struct GenericCellDef; }

namespace worldloom::apps {
struct HostedWorldSession;

namespace construction::authoring_building {

[[nodiscard]] bool UsableMaterial(const package::construction::GenericCellDef& cell) noexcept;
[[nodiscard]] core::Value Schema(const core::Value::Array& materials, int dimensions, bool annotated = false);

// Resolve approximate positions before presenting a generated proposal for approval.
[[nodiscard]] bool PlaceNearby(const HostedWorldSession& initial, core::Value& structures, std::string& error);

// Append ordinary cell edits only after checking the complete proposal against the initial world.
[[nodiscard]] bool Build(const HostedWorldSession& initial, const core::Value& structures,
                         core::Value::Array& edits, std::string& error);

} // namespace authoring_building
} // namespace worldloom::apps
