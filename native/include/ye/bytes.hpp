#pragma once
#include <cstdint>
#include <span>
#include <vector>
namespace ye {
using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;
} // namespace ye
