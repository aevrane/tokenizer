#include "tokenizer/TokenBinaryIO.h"

#include <ostream>

namespace Mina::Tokenizer
{
std::array<unsigned char, 2> TokenIdLittleEndianBytes(const std::uint16_t tokenId)
{
    return {
        static_cast<unsigned char>(tokenId & 0x00FFU),
        static_cast<unsigned char>((tokenId >> 8U) & 0x00FFU)
    };
}

void WriteTokenIdLittleEndian(std::ostream& stream, const std::uint16_t tokenId)
{
    const std::array<unsigned char, 2> bytes = TokenIdLittleEndianBytes(tokenId);
    stream.put(static_cast<char>(bytes[0]));
    stream.put(static_cast<char>(bytes[1]));
}
}
