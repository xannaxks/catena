#include "validator/core/status.hpp"

namespace catena::validator {

std::string Status::toString() const
{
	const char* name = "unknown";
	switch (code_)
	{
	case ErrorCode::ok: name = "ok"; break;
	case ErrorCode::invalid_argument: name = "invalid_argument"; break;
	case ErrorCode::not_found: name = "not_found"; break;
	case ErrorCode::already_exists: name = "already_exists"; break;
	case ErrorCode::io_error: name = "io_error"; break;
	case ErrorCode::corruption: name = "corruption"; break;
	case ErrorCode::queue_full: name = "queue_full"; break;
	case ErrorCode::connection_error: name = "connection_error"; break;
	case ErrorCode::timeout: name = "timeout"; break;
	case ErrorCode::protocol_error: name = "protocol_error"; break;
	case ErrorCode::persistence_failed: name = "persistence_failed"; break;
	case ErrorCode::invalid_state: name = "invalid_state"; break;
	case ErrorCode::unsupported: name = "unsupported"; break;
	case ErrorCode::closed: name = "closed"; break;
	}
	std::string result{name};
	if (!message_.empty())
	{
		result += ": ";
		result += message_;
	}
	return result;
}

} // namespace catena::validator
