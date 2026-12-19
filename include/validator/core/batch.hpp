/*
 * @file batch.hpp
 * @brief Canonical batch hashing and validation helpers.
 */

#pragma once

#include <cstddef>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Computes the canonical content hash of a batch.
///
/// The hash covers the batch identifier, author, timestamp, transaction count,
/// byte size, and serialized transaction bytes. The descriptor hash field is
/// excluded because it is the value being computed.
[[nodiscard]] Result<Hash> computeBatchHash(const Batch& batch);

/// @brief Validates batch metadata, sizes, and content hash.
[[nodiscard]] Status validateBatch(const Batch& batch, std::size_t max_batch_size);

} // namespace catena::validator
