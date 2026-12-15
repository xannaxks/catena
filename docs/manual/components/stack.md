# Techonological stack hints
Following file contains hints about
technological stack used in the project.
It is not a complete list of technologies used,
but rather a collection of hints that can improve latency of the system.

## Logging
For now, logging is done using `spdlog` library.
Some require to edit/define `spdlog.h` macros to improve performance of logging,
while some runtime configuration flags and patterns.
* spdlog - Low latency OSS logger.
* set SPDLOG_NO_THREAD_ID to skip querying OS/TLS for thread id.
* set CLOCK_REALTIME to CLOCK_REALTIME_COARSE to read cached kernel time instead of hardware read.
* set SPDLOG_NO_NAME to prevent `spdlog` from including the logger name in each log message.
* overrun_oldest to override oldest log messages when ring buffer is full.
* avoid SPDLOG_USE_STD_FORMAT config option to avoid using `std::format` which is slower than `fmt::format`.
* set SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_INFO to avoid logging debug messages, so disabled logs evaluate zero arguments and emit zero instructions.
* Use single-threaded sinks (_st, basic_file_sink_st) inside async loggers to avoid unnecessary locking overhead.
* Pre-size the async queue to a power of 2. Example: `spdlog::init_thread_pool(65536, 1)`.
* Instantiate with `spdlog::create_async_nb` so a full queue never parks the producer thread on a condition variable.
* Avoid flush_on on frequent levels. Never set `logger->flush_on(spdlog::level::info)`. Instead, flush only on err/critical or rely on `spdlog::flush_every(std::chrono::seconds(3))`.
* Keep log messages under ~250 bytes.
* 
## Networking:
* io_uring
* io_uring_setup / mmap
* io_enter
* 