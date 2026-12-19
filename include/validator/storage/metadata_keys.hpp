/*
 * @file metadata_keys.hpp
 * @brief Fixed metadata column-family keys.
 */

#pragma once

#include <string_view>

namespace catena::validator {

inline constexpr std::string_view kLatestBlockHeightKey = "meta:latest_block_height";
inline constexpr std::string_view kLatestBlockHashKey = "meta:latest_block_hash";

} // namespace catena::validator
