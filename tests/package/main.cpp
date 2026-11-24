#include <mdf/mdf.hpp>

#include <iostream>

int main()
{
    std::cout << "mdflib " << mdf::library_version() << '\n';
    return mdf::library_version() == mdf::version_string_v ? 0 : 1;
}
