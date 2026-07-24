#include "tokenizer/StrongHash.h"

#include <array>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>

#include <openssl/evp.h>

namespace Mina::Tokenizer
{
namespace
{
using DigestContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

DigestContext NewSha256Context()
{
    DigestContext context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1)
    {
        throw std::runtime_error("Unable to initialize SHA-256 context.");
    }
    return context;
}

std::string FinishHex(EVP_MD_CTX* context)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_DigestFinal_ex(context, digest.data(), &size) != 1)
    {
        throw std::runtime_error("Unable to finalize SHA-256 digest.");
    }

    std::ostringstream stream;
    stream << std::hex << std::setfill('0');
    for (unsigned int index = 0; index < size; ++index)
    {
        stream << std::setw(2) << static_cast<unsigned int>(digest[index]);
    }
    return stream.str();
}
}

std::string Sha256Hex(const std::string& value)
{
    DigestContext context = NewSha256Context();
    if (!value.empty()
        && EVP_DigestUpdate(context.get(), value.data(), value.size()) != 1)
    {
        throw std::runtime_error("Unable to update SHA-256 digest.");
    }
    return FinishHex(context.get());
}

std::string Sha256FileHex(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open())
    {
        throw std::runtime_error("Unable to open file for SHA-256: " + path.string());
    }

    DigestContext context = NewSha256Context();
    std::array<char, 64 * 1024> buffer{};
    while (stream)
    {
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = stream.gcount();
        if (count > 0
            && EVP_DigestUpdate(context.get(), buffer.data(), static_cast<std::size_t>(count)) != 1)
        {
            throw std::runtime_error("Unable to update SHA-256 for file: " + path.string());
        }
    }
    if (!stream.eof())
    {
        throw std::runtime_error("Unable to read file for SHA-256: " + path.string());
    }
    return FinishHex(context.get());
}
}
