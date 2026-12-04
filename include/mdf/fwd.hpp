//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Forward declarations of mdflib's public classes and of the internal types
// they refer to. Public handle classes (DataGroup, Channel, ...) are cheap,
// copyable, non-owning views; they stay valid as long as the mdf::File they
// were obtained from (or a File it was moved into) is alive.

namespace mdf {

class File;
class Header;
class HistoryEntry;
class DataGroup;
class ChannelGroup;
class Channel;
class Conversion;
class SourceInfo;

namespace detail {
struct Access;
struct FileImpl;
namespace model {
struct File;
struct Header;
struct HistoryEntry;
struct DataGroup;
struct ChannelGroup;
struct Channel;
struct Conversion;
struct SourceInfo;
} // namespace model
} // namespace detail

} // namespace mdf
