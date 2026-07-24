#pragma once

#include <array>
#include <cstdint>
#include <iosfwd>

namespace Mina::Tokenizer
{
[[nodiscard]]
std::array<unsigned char, 2> TokenIdLittleEndianBytes(std::uint16_t tokenId);

void WriteTokenIdLittleEndian(std::ostream& stream, std::uint16_t tokenId);
}
