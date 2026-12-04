//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Thread-safe LRU cache for decompressed data blocks, shared by all readers of
// a file. Entries are reference-counted: a block handed out stays valid even
// if it is evicted meanwhile.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace mdf::detail {

class BlockCache
{
public:
    using Block = std::shared_ptr<const std::vector<std::byte>>;

    struct Stats
    {
        std::uint64_t hits = 0;
        std::uint64_t misses = 0;
        std::size_t entries = 0;
        std::size_t bytes = 0;
    };

    /// `budget` is the maximum total size of cached blocks in bytes; the most
    /// recently used block is always kept. A budget of 0 disables caching.
    explicit BlockCache(std::size_t budget) : m_budget(budget) {}

    /// Returns the block for `key`, calling `load` on a miss. `load` runs
    /// outside the lock; if two threads miss concurrently, both load and the
    /// first result is kept.
    [[nodiscard]] Block GetOrLoad(std::uint64_t key, const std::function<std::vector<std::byte>()>& load);

    [[nodiscard]] Stats GetStats() const;

private:
    struct Entry
    {
        std::uint64_t key;
        Block block;
    };

    void Evict();

    mutable std::mutex m_mutex;
    std::size_t m_budget;
    std::size_t m_bytes = 0;
    std::list<Entry> m_lru; // front = most recently used
    std::unordered_map<std::uint64_t, std::list<Entry>::iterator> m_index;
    std::uint64_t m_hits = 0;
    std::uint64_t m_misses = 0;
};

} // namespace mdf::detail
