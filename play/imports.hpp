#pragma once
#include <worldloom/sdk/v1/runtime.hpp>
#include <atomic>

namespace worldloom::apps::construction {
inline std::atomic<const sdk::RuntimeServicesV1*> runtime_services{};
inline bool BindRuntime(const package::native::Imports& imports) noexcept {
    const auto* api=imports.Find<sdk::RuntimeServicesV1>("host","runtime.v1");
    if (!api || api->layout!=sdk::RuntimeServicesV1::LocalLayout()) return false;
    runtime_services.store(api);
    return true;
}
inline const sdk::RuntimeServicesV1& Runtime() noexcept {return *runtime_services.load();}
inline sdk::View View(const RuntimeWorld& w) {return Runtime().Inspect(w);}
inline sdk::Edit View(RuntimeWorld& w) {return Runtime().Modify(w);}
} // namespace worldloom::apps::construction
