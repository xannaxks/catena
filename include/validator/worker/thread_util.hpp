/*
 * @file thread_util.hpp
 * @brief Best-effort thread affinity helper for worker and consensus threads.
 */

#pragma once

#include <cstdint>

#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif

namespace catena::validator {

/// @brief Pins the calling thread to @p cpu when @p cpu is non-negative.
inline void applyThreadCpuAffinity(std::int32_t cpu) noexcept
{
#ifdef __linux__
	if (cpu < 0)
	{
		return;
	}
	cpu_set_t set;
	CPU_ZERO(&set);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-conversion"
	CPU_SET(static_cast<int>(cpu), &set);
#pragma GCC diagnostic pop
	(void)pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#else
	(void)cpu;
#endif
}

} // namespace catena::validator
