#pragma once

// Byte-order helpers. All loads/stores go through std::memcpy, so unaligned
// access is well-defined; compilers lower these to single (swapping) loads.

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#if defined(_MSC_VER)
#include <stdlib.h>
#endif

static_assert(std::endian::native == std::endian::little || std::endian::native == std::endian::big,
              "mdflib requires a little- or big-endian platform");

namespace mdf::detail {

template <typename T>
concept Loadable = std::is_arithmetic_v<T> && !std::is_same_v<T, bool>;

template <std::integral T>
[[nodiscard]] constexpr T byteswap(T value) noexcept
{
#if defined(__cpp_lib_byteswap)
    return std::byteswap(value);
#else
    using U = std::make_unsigned_t<T>;
    auto u = static_cast<U>(value);
    if constexpr (sizeof(T) == 1) {
        return value;
    } else {
        if (!std::is_constant_evaluated()) {
#if defined(_MSC_VER) && !defined(__clang__)
            if constexpr (sizeof(T) == 2) {
                return static_cast<T>(_byteswap_ushort(u));
            } else if constexpr (sizeof(T) == 4) {
                return static_cast<T>(_byteswap_ulong(u));
            } else if constexpr (sizeof(T) == 8) {
                return static_cast<T>(_byteswap_uint64(u));
            }
#elif defined(__GNUC__) || defined(__clang__)
            if constexpr (sizeof(T) == 2) {
                return static_cast<T>(__builtin_bswap16(u));
            } else if constexpr (sizeof(T) == 4) {
                return static_cast<T>(__builtin_bswap32(u));
            } else if constexpr (sizeof(T) == 8) {
                return static_cast<T>(__builtin_bswap64(u));
            }
#endif
        }
        // Work in uint64_t to avoid integer promotion of narrow types to int.
        std::uint64_t src = u;
        std::uint64_t result = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            result = (result << 8U) | (src & 0xFFU);
            src >>= 8U;
        }
        return static_cast<T>(static_cast<U>(result));
    }
#endif
}

/// Unsigned integer type of the same size as T.
template <Loadable T>
using uint_of_size_t = std::conditional_t<
    sizeof(T) == 1, std::uint8_t,
    std::conditional_t<sizeof(T) == 2, std::uint16_t, std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>>;

/// Loads a T stored with the given byte order from (possibly unaligned) memory.
template <Loadable T>
[[nodiscard]] inline T load(const std::byte* src, std::endian order) noexcept
{
    using U = uint_of_size_t<T>;
    U raw;
    std::memcpy(&raw, src, sizeof(U));
    if (order != std::endian::native) {
        raw = byteswap(raw);
    }
    return std::bit_cast<T>(raw);
}

template <Loadable T>
[[nodiscard]] inline T load_le(const std::byte* src) noexcept
{
    return load<T>(src, std::endian::little);
}

template <Loadable T>
[[nodiscard]] inline T load_be(const std::byte* src) noexcept
{
    return load<T>(src, std::endian::big);
}

/// Stores a T with the given byte order into (possibly unaligned) memory.
template <Loadable T>
inline void store(std::byte* dst, T value, std::endian order) noexcept
{
    using U = uint_of_size_t<T>;
    auto raw = std::bit_cast<U>(value);
    if (order != std::endian::native) {
        raw = byteswap(raw);
    }
    std::memcpy(dst, &raw, sizeof(U));
}

template <Loadable T>
inline void store_le(std::byte* dst, T value) noexcept
{
    store<T>(dst, value, std::endian::little);
}

template <Loadable T>
inline void store_be(std::byte* dst, T value) noexcept
{
    store<T>(dst, value, std::endian::big);
}

} // namespace mdf::detail
