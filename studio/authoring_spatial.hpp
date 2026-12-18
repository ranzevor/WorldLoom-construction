#pragma once

#include <worldloom/core/value.hpp>

#include <string>

namespace worldloom::kernel { struct WorldCheckpoint; }

namespace worldloom::apps {

struct HostedWorldSession;

namespace construction::map_edits {

// The caller owns the isolated session and its synchronized projection.
[[nodiscard]] core::Value SpatialView(const HostedWorldSession& session, const core::Value& view);

// A null precondition captures the original cell. A replay must match it.
// draft_base is the source checkpoint immediately before this replay started.
[[nodiscard]] bool ApplyCell(HostedWorldSession& isolated, const core::Value& edit,
                             core::Value& precondition, std::string& error,
                             const kernel::WorldCheckpoint* draft_base = nullptr);

} // namespace authoring
} // namespace worldloom::apps
