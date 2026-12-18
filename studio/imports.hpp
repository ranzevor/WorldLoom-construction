#pragma once
#include "play/imports.hpp"
#include <worldloom/sdk/v1/studio.hpp>
#include <atomic>

namespace worldloom::apps::construction {
inline std::atomic<const sdk::StudioServicesV1*> studio_services{};
inline bool BindStudio(const package::native::Imports& imports) noexcept {
    const auto* api=imports.Find<sdk::StudioServicesV1>("host","studio.v1");
    if (!api || api->layout!=sdk::StudioServicesV1::LocalLayout()) return false;
    studio_services.store(api);
    return true;
}
inline const sdk::StudioServicesV1& Studio() noexcept {return *studio_services.load();}
inline sdk::View View(const HostedWorldSession& s) {return Runtime().Inspect(Studio().Observe(s));}
inline sdk::Edit View(HostedWorldSession& s) {return Runtime().Modify(Studio().Live(s));}
} // namespace worldloom::apps::construction
