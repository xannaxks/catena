/*
 * @file io.hpp
 * @brief Thin RAII wrapper around a Linux io_uring instance.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include <liburing.h>

#include "validator/core/status.hpp"

namespace catena::validator {

/// @brief Owns one io_uring instance and exposes completion polling.
class IoRing {
public:
	/// @brief Creates and initializes an io_uring with @p entries SQ entries.
	[[nodiscard]] static Result<std::unique_ptr<IoRing>> create(std::size_t entries);

	~IoRing();

	IoRing(const IoRing&) = delete;
	IoRing& operator=(const IoRing&) = delete;

	/// @brief Submits queued SQEs.
	[[nodiscard]] Status submit();

	/// @brief Non-blocking peek for one completion.
	/// @return true when @p cqe was populated; false when the CQ is empty.
	[[nodiscard]] Result<bool> peek(io_uring_cqe*& cqe);

	/// @brief Releases a completion returned by peek().
	void cqeSeen(io_uring_cqe* cqe) noexcept;

	/// @brief Returns the underlying liburing ring.
	[[nodiscard]] io_uring* raw() noexcept { return &ring_; }

private:
	explicit IoRing(io_uring ring) : ring_(ring) {}

	io_uring ring_{};
	bool initialized_{true};
};

} // namespace catena::validator
