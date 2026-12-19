#include "validator/worker/main_thread.hpp"

#include <chrono>
#include <cstring>
#include <exception>
#include <string>
#include <thread>

#include "validator/core/batch.hpp"
#include "validator/storage/serialization/codec.hpp"
#include "validator/worker/thread_util.hpp"

namespace catena::validator {

namespace {

std::uint64_t monotonicNowMs()
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

std::uint64_t wallClockNowMs()
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch())
			.count());
}

} // namespace

MainThread::MainThread(
	const WorkerConfig& worker_config,
	const NetworkConfig& network_config,
	WorkerQueues& queues,
	BufferPool& transaction_pool,
	BufferPool& batch_pool,
	BatchStore& batch_store,
	WorkerStats& stats)
	: worker_config_(worker_config)
	, network_config_(network_config)
	, queues_(queues)
	, transaction_pool_(transaction_pool)
	, batch_pool_(batch_pool)
	, batch_store_(batch_store)
	, stats_(stats)
	, builder_(
		  worker_config.max_batch_transactions,
		  worker_config.max_batch_size,
		  worker_config.max_batch_delay_ms)
{
}

MainThread::~MainThread()
{
	stop();
}

Status MainThread::start()
{
	try
	{
		thread_ = std::thread(&MainThread::run, this);
	}
	catch (const std::exception& error)
	{
		return Status::error(
			ErrorCode::invalid_state,
			std::string("failed to start Main thread: ") + error.what());
	}
	return Status::success();
}

void MainThread::stop()
{
	stop_requested_.store(true, std::memory_order_release);
	if (thread_.joinable())
	{
		thread_.join();
	}
}

void MainThread::run()
{
	applyThreadCpuAffinity(worker_config_.main_cpu);
	while (!stop_requested_.load(std::memory_order_acquire))
	{
		bool did_work = false;

		if (pending_persistence_event_.has_value())
		{
			if (queues_.persistence_completion.push(*pending_persistence_event_))
			{
				pending_persistence_event_.reset();
				did_work = true;
			}
		}
		if (pending_available_.has_value())
		{
			if (queues_.available_batch_ingress.push(*pending_available_))
			{
				pending_available_.reset();
				stats_.dissemination_completions.fetch_add(1, std::memory_order_relaxed);
				did_work = true;
			}
		}

		if (!pending_persistence_event_.has_value())
		{
			const auto before = stats_.incoming_batches_persisted.load(std::memory_order_relaxed);
			processIncomingBatches();
			if (stats_.incoming_batches_persisted.load(std::memory_order_relaxed) != before)
			{
				did_work = true;
			}
			if (pending_persistence_event_.has_value())
			{
				did_work = true;
			}
		}

		if (!pending_available_.has_value())
		{
			processDisseminationCompletions();
			if (pending_available_.has_value())
			{
				did_work = true;
			}
		}

		const auto now_mono = monotonicNowMs();
		const auto now_wall = wallClockNowMs();
		if (pending_local_batch_.has_value()
			&& now_mono >= next_persistence_retry_ms_)
		{
			advanceLocalPersistence();
			did_work = true;
		}

		if (pending_outbound_.has_value())
		{
			if (queues_.batch_outbound.push(*pending_outbound_))
			{
				pending_outbound_.reset();
				did_work = true;
			}
		}

		if (!pending_local_batch_.has_value() && !pending_outbound_.has_value())
		{
			processTransactions(now_mono, now_wall);
			if (!builder_.empty() && builder_.delayExpired(now_mono))
			{
				finalizeLocalBatch(now_wall);
				did_work = true;
			}
		}

		if (!did_work)
		{
			if (!worker_config_.busy_polling)
			{
				std::this_thread::sleep_for(std::chrono::microseconds(100));
			}
			else
			{
				std::this_thread::yield();
			}
		}
	}
}

void MainThread::processTransactions(std::uint64_t now_mono_ms, std::uint64_t now_wall_ms)
{
	TransactionDescriptor descriptor{};
	for (std::size_t processed = 0; processed < 256; ++processed)
	{
		if (pending_local_batch_.has_value() || pending_outbound_.has_value())
		{
			return;
		}
		if (!queues_.transaction_ingress.pop(descriptor))
		{
			return;
		}
		processTransaction(descriptor, now_mono_ms, now_wall_ms);
		if (!builder_.empty() && builder_.reachedSizeThreshold())
		{
			finalizeLocalBatch(now_wall_ms);
			return;
		}
	}
}

void MainThread::processTransaction(
	const TransactionDescriptor& descriptor,
	std::uint64_t now_mono_ms,
	std::uint64_t now_wall_ms)
{
	if (descriptor.buffer_slot == kInvalidBufferSlot)
	{
		return;
	}
	const auto slot_buffer = transaction_pool_.buffer(descriptor.buffer_slot);
	const auto end = static_cast<std::size_t>(descriptor.offset) + descriptor.length;
	if (slot_buffer.size() < descriptor.length || end > slot_buffer.size())
	{
		transaction_pool_.release(descriptor.buffer_slot);
		return;
	}
	const auto payload = slot_buffer.subspan(descriptor.offset, descriptor.length);

	if (!builder_.canAdd(payload.size()))
	{
		if (!builder_.empty())
		{
			finalizeLocalBatch(now_wall_ms);
		}
		if (!builder_.canAdd(payload.size()))
		{
			transaction_pool_.release(descriptor.buffer_slot);
			return;
		}
	}
	const auto added = builder_.addTransaction(payload, now_mono_ms);
	transaction_pool_.release(descriptor.buffer_slot);
	if (!added.ok())
	{
		return;
	}
}

void MainThread::finalizeLocalBatch(std::uint64_t now_wall_ms)
{
	if (builder_.empty() || pending_local_batch_.has_value())
	{
		return;
	}
	const auto batch_id = next_batch_id_++;
	auto finalized = builder_.finalize(
		network_config_.validator_id,
		batch_id,
		now_wall_ms);
	if (!finalized.has_value())
	{
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	pending_local_batch_ = std::move(*finalized);
	pending_local_persisted_ = false;
}

void MainThread::advanceLocalPersistence()
{
	if (!pending_local_batch_.has_value())
	{
		return;
	}
	if (!pending_local_persisted_)
	{
		const auto stored = batch_store_.put(*pending_local_batch_);
		if (!stored.has_value())
		{
			stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
			next_persistence_retry_ms_ = monotonicNowMs() + 5;
			return;
		}
		pending_local_persisted_ = true;
		stats_.local_batches_persisted.fetch_add(1, std::memory_order_relaxed);
	}

	if (pending_outbound_.has_value())
	{
		return;
	}

	const auto encoded = encodeBatch(*pending_local_batch_);
	if (!encoded.has_value())
	{
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_local_batch_.reset();
		pending_local_persisted_ = false;
		return;
	}

	const auto slot = batch_pool_.acquire();
	if (slot == kInvalidBufferSlot)
	{
		return;
	}
	const auto storage = batch_pool_.buffer(slot);
	if (storage.size() < encoded->size())
	{
		batch_pool_.release(slot);
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_local_batch_.reset();
		pending_local_persisted_ = false;
		return;
	}
	std::memcpy(storage.data(), encoded->data(), encoded->size());

	OutboundBatch outbound{};
	outbound.batch = pending_local_batch_->descriptor;
	outbound.buffer_slot = slot;
	outbound.payload_length = static_cast<std::uint32_t>(encoded->size());
	outbound.timestamp = pending_local_batch_->timestamp;
	pending_outbound_ = outbound;
	pending_local_batch_.reset();
	pending_local_persisted_ = false;
}

void MainThread::processIncomingBatches()
{
	IncomingBatch incoming{};
	while (!pending_persistence_event_.has_value()
		&& queues_.batch_inbound.pop(incoming))
	{
		handleIncomingBatch(incoming);
	}
}

void MainThread::handleIncomingBatch(const IncomingBatch& incoming)
{
	PersistenceCompletionEvent completion{};
	completion.batch = incoming.batch;
	completion.outcome = PersistenceOutcome::failed;

	if (incoming.buffer_slot == kInvalidBufferSlot || incoming.payload_length == 0)
	{
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_persistence_event_ = completion;
		return;
	}
	const auto storage = batch_pool_.buffer(incoming.buffer_slot);
	if (incoming.payload_length > storage.size())
	{
		batch_pool_.release(incoming.buffer_slot);
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_persistence_event_ = completion;
		return;
	}

	const auto decoded = decodeBatch(storage.first(incoming.payload_length));
	if (!decoded.has_value())
	{
		batch_pool_.release(incoming.buffer_slot);
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_persistence_event_ = completion;
		return;
	}
	const auto& batch = *decoded;
	const auto valid = validateBatch(batch, worker_config_.max_batch_size);
	if (!valid.ok()
		|| batch.descriptor.hash != incoming.batch.hash
		|| batch.descriptor.id != incoming.batch.id)
	{
		batch_pool_.release(incoming.buffer_slot);
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_persistence_event_ = completion;
		return;
	}

	const auto stored = batch_store_.put(batch);
	batch_pool_.release(incoming.buffer_slot);
	if (!stored.has_value())
	{
		stats_.persistence_failures.fetch_add(1, std::memory_order_relaxed);
		pending_persistence_event_ = completion;
		return;
	}
	completion.batch = batch.descriptor;
	completion.outcome = *stored == BatchPutResult::stored
		? PersistenceOutcome::persisted
		: PersistenceOutcome::already_persisted;
	if (completion.outcome == PersistenceOutcome::persisted)
	{
		stats_.incoming_batches_persisted.fetch_add(1, std::memory_order_relaxed);
	}
	else
	{
		stats_.incoming_batches_duplicate.fetch_add(1, std::memory_order_relaxed);
	}
	pending_persistence_event_ = completion;
}

void MainThread::processDisseminationCompletions()
{
	DisseminationCompletionEvent event{};
	while (!pending_available_.has_value()
		&& queues_.dissemination_completion.pop(event))
	{
		AvailableBatch available{};
		available.batch = event.batch;
		available.timestamp = event.timestamp;
		pending_available_ = available;
	}
}

void MainThread::flushPendingQueues()
{
	if (pending_persistence_event_.has_value()
		&& queues_.persistence_completion.push(*pending_persistence_event_))
	{
		pending_persistence_event_.reset();
	}
	if (pending_available_.has_value()
		&& queues_.available_batch_ingress.push(*pending_available_))
	{
		pending_available_.reset();
	}
}

} // namespace catena::validator
