//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/mdf.hpp>

#include <iostream>

int main()
{
    std::cout << "mdflib " << mdf::LibraryVersion() << '\n';
    return mdf::LibraryVersion() == mdf::version_string_v ? 0 : 1;
}
