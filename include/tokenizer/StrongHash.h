#pragma once

#include <filesystem>
#include <string>

namespace Mina::Tokenizer
{
[[nodiscard]]
std::string Sha256Hex(const std::string& value);

[[nodiscard]]
std::string Sha256FileHex(const std::filesystem::path& path);
}
