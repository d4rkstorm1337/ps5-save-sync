#include "elevation.hpp"
extern "C" int native_elevate_request(void)
{
    const auto result = elevation::request(elevation::Capability::filesystem);
    return result == elevation::Status::ok ? 1 : 0;
}
extern "C" const char *native_elevate_path(void)
{
    return elevation::path();
}
