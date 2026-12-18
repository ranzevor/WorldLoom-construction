#include "play/imports.hpp"
#include <worldloom/package/extension_toolchain.hpp>
#include <worldloom/sdk/v1/play.hpp>

namespace worldloom::package {
const PackageExtension& ConstructionPackageExtension();
}
namespace worldloom::apps {
const PlayExtension& ConstructionPlayExtension();
namespace native=worldloom::package::native;

WORLDLOOM_NATIVE_ENTRY const native::Exports* WORLDLOOM_NATIVE_CALL worldloom_extension_v1(
        const native::Imports* host) noexcept {
    if (!native::Compatible(host) || !construction::BindRuntime(*host)) return nullptr;
    try {
        static const native::Service services[]{
            native::Provide("package","construction.v1",package::ConstructionPackageExtension()),
            native::Provide("play","construction.v1",ConstructionPlayExtension())
        };
        static const auto api=native::Publish(WORLDLOOM_EXTENSION_ID,WORLDLOOM_EXTENSION_VERSION,services);
        return &api;
    } catch (...) {return nullptr;}
}
} // namespace worldloom::apps
