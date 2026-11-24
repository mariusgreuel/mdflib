#include <mdf/version.hpp>

namespace mdf {

std::string_view library_version() noexcept
{
    return version_string_v;
}

} // namespace mdf
