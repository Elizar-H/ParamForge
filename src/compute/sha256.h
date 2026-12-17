#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace pf::compute
{
using Sha256Digest = std::array<std::uint8_t, 32>;

// SHA-256 for deterministic project/program revision bytes (not authentication).
// Bytes are used as supplied, including NUL; this class performs no text conversion.
class Sha256 final
{
  public:
    void update(std::string_view bytes) noexcept;
    Sha256Digest digest() const noexcept;

  private:
    void compress(const unsigned char* block) noexcept;
    std::array<std::uint32_t, 8> state = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                         0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::array<unsigned char, 64> buffer{};
    std::size_t buffered = 0;
    std::uint64_t byteCount = 0;
};

Sha256Digest sha256(std::string_view bytes) noexcept;
// Uppercase hexadecimal; revision IDs use the first 16 of these 64 characters.
std::string sha256Hex(const Sha256Digest& digest);
} // namespace pf::compute
