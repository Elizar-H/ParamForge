#include "sha256.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace pf::compute
{
namespace
{
static_assert(std::numeric_limits<unsigned char>::digits == 8);

// FIPS PUB 180-4, section 4.2.2.
constexpr std::array<std::uint32_t, 64> roundConstants = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

std::uint32_t bigEndianWord(const unsigned char* block) noexcept
{
    return (std::uint32_t{block[0]} << 24u) | (std::uint32_t{block[1]} << 16u) |
           (std::uint32_t{block[2]} << 8u) | std::uint32_t{block[3]};
}
} // namespace

void Sha256::compress(const unsigned char* block) noexcept
{
    std::array<std::uint32_t, 64> words;
    for (std::size_t i = 0; i < 16; ++i)
        words[i] = bigEndianWord(block + 4 * i);
    for (std::size_t i = 16; i < words.size(); ++i)
    {
        const auto a = words[i - 15];
        const auto b = words[i - 2];
        const auto s0 = std::rotr(a, 7) ^ std::rotr(a, 18) ^ (a >> 3u);
        const auto s1 = std::rotr(b, 17) ^ std::rotr(b, 19) ^ (b >> 10u);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (std::size_t i = 0; i < words.size(); ++i)
    {
        const auto s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const auto choose = (e & f) ^ (~e & g);
        const auto t1 = h + s1 + choose + roundConstants[i] + words[i];
        const auto s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const auto majority = (a & b) ^ (a & c) ^ (b & c);
        const auto t2 = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    const std::array<std::uint32_t, 8> next = {a, b, c, d, e, f, g, h};
    for (std::size_t i = 0; i < state.size(); ++i)
        state[i] += next[i];
}

void Sha256::update(std::string_view bytes) noexcept
{
    if (bytes.empty())
        return;
    byteCount += static_cast<std::uint64_t>(bytes.size());
    if (buffered != 0)
    {
        const auto take = std::min(bytes.size(), buffer.size() - buffered);
        std::memcpy(buffer.data() + buffered, bytes.data(), take);
        buffered += take;
        bytes.remove_prefix(take);
        if (buffered == buffer.size())
        {
            compress(buffer.data());
            buffered = 0;
        }
    }
    while (bytes.size() >= buffer.size())
    {
        compress(reinterpret_cast<const unsigned char*>(bytes.data()));
        bytes.remove_prefix(buffer.size());
    }
    if (!bytes.empty())
    {
        std::memcpy(buffer.data(), bytes.data(), bytes.size());
        buffered = bytes.size();
    }
}

Sha256Digest Sha256::digest() const noexcept
{
    // Pad a copy, so callers can continue feeding a calculator after a snapshot.
    auto copy = *this;
    auto& final = copy.buffer;
    auto used = copy.buffered;
    const auto bitLength = byteCount * 8u;
    final[used++] = 0x80u;
    if (used > 56)
    {
        std::fill(final.data() + used, final.data() + final.size(), static_cast<unsigned char>(0));
        copy.compress(final.data());
        used = 0;
    }
    std::fill(final.data() + used, final.data() + 56, static_cast<unsigned char>(0));
    for (std::size_t i = 0; i < 8; ++i)
        final[63 - i] = static_cast<unsigned char>(bitLength >> (8u * i));
    copy.compress(final.data());

    Sha256Digest result{};
    for (std::size_t i = 0; i < copy.state.size(); ++i)
        for (std::size_t j = 0; j < 4; ++j)
            result[4 * i + j] = static_cast<std::uint8_t>(copy.state[i] >> (24u - 8u * j));
    return result;
}

Sha256Digest sha256(std::string_view bytes) noexcept
{
    Sha256 hash;
    hash.update(bytes);
    return hash.digest();
}

std::string sha256Hex(const Sha256Digest& digest)
{
    constexpr std::string_view digits = "0123456789ABCDEF";
    std::string hex;
    hex.reserve(2 * digest.size());
    for (const auto byte : digest)
    {
        hex.push_back(digits[byte >> 4u]);
        hex.push_back(digits[byte & 0x0fu]);
    }
    return hex;
}
} // namespace pf::compute
