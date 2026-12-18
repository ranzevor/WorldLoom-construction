#include "play/imports.hpp"
#include "studio/imports.hpp"
#include <worldloom/sdk/v1/studio.hpp>

namespace worldloom::apps {
const StudioExtension& ConstructionStudioExtension();
namespace native=worldloom::package::native;

WORLDLOOM_NATIVE_ENTRY const native::Exports* WORLDLOOM_NATIVE_CALL worldloom_extension_v1(
        const native::Imports* host) noexcept {
    if (!native::Compatible(host) || !construction::BindRuntime(*host) || !construction::BindStudio(*host)) return nullptr;
    try {
        static const native::Service services[]{
            native::Provide("studio","construction.v1",ConstructionStudioExtension())
        };
        static const auto api=native::Publish(WORLDLOOM_EXTENSION_ID,WORLDLOOM_EXTENSION_VERSION,services);
        return &api;
    } catch (...) {return nullptr;}
}
} // namespace worldloom::apps
