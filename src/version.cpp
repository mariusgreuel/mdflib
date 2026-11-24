#include <mdf/version.hpp>

namespace mdf {

std::string_view LibraryVersion() noexcept
{
    return version_string_v;
}

} // namespace mdf
