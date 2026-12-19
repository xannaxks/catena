/*
 * @file status.hpp
 * @brief Recoverable error handling used across Catena components.
 */

#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>

namespace catena::validator {

/// @brief Error categories for recoverable operational failures.
enum class ErrorCode : std::uint8_t {
	ok = 0,
	invalid_argument,
	not_found,
	already_exists,
	io_error,
	corruption,
	queue_full,
	connection_error,
	timeout,
	protocol_error,
	persistence_failed,
	invalid_state,
	unsupported,
	closed,
};

/// @brief Lightweight status value carrying an error code and diagnostic text.
class Status {
public:
	Status() = default;

	Status(ErrorCode code, std::string message)
		: code_(code), message_(std::move(message))
	{
	}

	/// @brief Construct a successful status.
	[[nodiscard]] static Status success() { return Status{}; }

	/// @brief Construct an error status.
	[[nodiscard]] static Status error(ErrorCode code, std::string message = {})
	{
		return Status{code, std::move(message)};
	}

	/// @brief Returns true when the operation succeeded.
	[[nodiscard]] bool ok() const noexcept { return code_ == ErrorCode::ok; }

	/// @brief Returns true when the operation succeeded.
	explicit operator bool() const noexcept { return ok(); }

	/// @brief Error code; ErrorCode::ok on success.
	[[nodiscard]] ErrorCode code() const noexcept { return code_; }

	/// @brief Human-readable diagnostic message.
	[[nodiscard]] const std::string& message() const noexcept { return message_; }

	/// @brief Returns a printable representation of the status.
	[[nodiscard]] std::string toString() const;

private:
	ErrorCode code_{ErrorCode::ok};
	std::string message_{};
};

/// @brief Result type for recoverable operational errors.
template <typename T>
using Result = std::expected<T, Status>;

/// @brief Convenience wrapper for returning an error from a Result-returning function.
[[nodiscard]] inline std::unexpected<Status> makeError(ErrorCode code, std::string message = {})
{
	return std::unexpected(Status::error(code, std::move(message)));
}

} // namespace catena::validator
