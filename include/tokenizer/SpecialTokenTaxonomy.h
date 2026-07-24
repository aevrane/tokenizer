#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace Mina::Tokenizer
{
struct SpecialTokenCategory
{
    std::string name;
    std::string slug;
    std::vector<std::string> tokens;
};

inline constexpr std::size_t RUN3_CONTROL_TOKEN_COUNT = 4;
inline constexpr std::size_t RUN3_ARCHITECTURAL_TOKEN_COUNT = 452;
inline constexpr std::size_t RUN3_TOTAL_SPECIAL_TOKEN_COUNT =
    RUN3_CONTROL_TOKEN_COUNT + RUN3_ARCHITECTURAL_TOKEN_COUNT;
inline constexpr std::size_t RUN3_TOTAL_VOCAB_SIZE = 32000;
inline constexpr std::size_t RUN3_NON_SPECIAL_PIECE_BUDGET =
    RUN3_TOTAL_VOCAB_SIZE - RUN3_TOTAL_SPECIAL_TOKEN_COUNT;

[[nodiscard]]
const std::vector<std::string>& GetRun3ControlTokens();

[[nodiscard]]
const std::vector<SpecialTokenCategory>& GetRun3ArchitecturalTokenCategories();

[[nodiscard]]
const std::vector<std::string>& GetRun3ArchitecturalTokens();
}
