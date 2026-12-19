#include "validator/networking/io.hpp"

#include <cerrno>
#include <cstring>
#include <string>

namespace catena::validator {

Result<std::unique_ptr<IoRing>> IoRing::create(std::size_t entries)
{
	if (entries == 0)
	{
		return makeError(ErrorCode::invalid_argument, "io_uring entries must be non-zero");
	}
	io_uring ring{};
	const auto result = io_uring_queue_init(static_cast<unsigned>(entries), &ring, 0);
	if (result < 0)
	{
		return makeError(
			ErrorCode::io_error,
			std::string("io_uring_queue_init failed: ") + std::strerror(-result));
	}
	return std::unique_ptr<IoRing>(new IoRing(ring));
}

IoRing::~IoRing()
{
	if (initialized_)
	{
		io_uring_queue_exit(&ring_);
	}
}

Status IoRing::submit()
{
	const auto result = io_uring_submit(&ring_);
	if (result < 0)
	{
		return Status::error(
			ErrorCode::io_error,
			std::string("io_uring_submit failed: ") + std::strerror(-result));
	}
	return Status::success();
}

Result<bool> IoRing::peek(io_uring_cqe*& cqe)
{
	const auto result = io_uring_peek_cqe(&ring_, &cqe);
	if (result == 0)
	{
		return true;
	}
	if (result == -EAGAIN)
	{
		return false;
	}
	return makeError(
		ErrorCode::io_error,
		std::string("io_uring_peek_cqe failed: ") + std::strerror(-result));
}

void IoRing::cqeSeen(io_uring_cqe* cqe) noexcept
{
	io_uring_cqe_seen(&ring_, cqe);
}

} // namespace catena::validator
