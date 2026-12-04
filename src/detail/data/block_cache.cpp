//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/data/block_cache.hpp"

namespace mdf::detail {

BlockCache::Block BlockCache::GetOrLoad(std::uint64_t key, const std::function<std::vector<std::byte>()>& load)
{
    {
        const std::scoped_lock lock(m_mutex);
        if (const auto it = m_index.find(key); it != m_index.end()) {
            ++m_hits;
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return it->second->block;
        }
        ++m_misses;
    }

    auto block = std::make_shared<const std::vector<std::byte>>(load());
    if (m_budget == 0) {
        return block;
    }

    const std::scoped_lock lock(m_mutex);
    if (const auto it = m_index.find(key); it != m_index.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second); // loaded concurrently
        return it->second->block;
    }
    m_lru.push_front({key, block});
    m_index.emplace(key, m_lru.begin());
    m_bytes += block->size();
    Evict();
    return block;
}

void BlockCache::Evict()
{
    while (m_bytes > m_budget && m_lru.size() > 1) {
        const Entry& last = m_lru.back();
        m_bytes -= last.block->size();
        m_index.erase(last.key);
        m_lru.pop_back();
    }
}

BlockCache::Stats BlockCache::GetStats() const
{
    const std::scoped_lock lock(m_mutex);
    return {m_hits, m_misses, m_lru.size(), m_bytes};
}

} // namespace mdf::detail
