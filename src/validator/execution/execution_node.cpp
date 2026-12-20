#include "validator/execution/execution_node.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "validator/core/batch.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/storage/serialization/codec.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/worker/thread_util.hpp"

namespace catena::validator {

Hash computeBlockHash(const Block& block)
{
	BinaryWriter writer;
	writer.writeU8(1);
	writer.writeU64(block.height);
	writer.writeHash(block.previous_hash);
	writer.writeU64(block.timestamp);
	writer.writeU32(static_cast<std::uint32_t>(block.batches.size()));
	for (const auto& batch : block.batches)
	{
		writer.writeU64(batch.id);
		writer.writeHash(batch.hash);
	}
	writer.writeHash(block.state_root);
	const auto digest = sha256(writer.data());
	return digest ? *digest : Hash{};
}

Hash computeStateRoot(const std::map<PublicKey, AccountState>& accounts)
{
	BinaryWriter writer;
	for (const auto& [public_key, state] : accounts)
	{
		writer.writePublicKey(public_key);
		writer.writeU64(state.balance);
		writer.writeU64(state.nonce);
	}
	const auto digest = sha256(writer.data());
	return digest ? *digest : Hash{};
}

struct ExecutionNode::Impl {
	ValidatorConfig config_;
	Database& database_;
	BoundedSPSCRing<OrderedBatchOutput>& ordered_batch_output_;
	BoundedSPSCRing<ExecutionCompletionEvent>& execution_completion_;
	ExecutionStats stats_;
	BatchStore batch_store_;
	StateStore state_store_;
	BlockStore block_store_;

	std::unordered_map<PublicKey, AccountState, PublicKeyHash> account_cache_;
	std::map<PublicKey, AccountState> pending_updates_;
	std::vector<OrderedBatchOutput> current_outputs_;
	std::uint64_t current_height_{0};
	std::uint64_t current_timestamp_{0};
	std::uint64_t last_committed_height_{0};
	Hash last_committed_hash_{};
	std::deque<ExecutionCompletionEvent> pending_completions_;

	bool initialized_{false};
	std::atomic<bool> fatal_{false};
	std::atomic<bool> running_{false};
	std::atomic<bool> stop_requested_{false};
	bool started_{false};
	std::thread thread_;

	Impl(
		const ValidatorConfig& config,
		Database& database,
		BoundedSPSCRing<OrderedBatchOutput>& ordered_batch_output,
		BoundedSPSCRing<ExecutionCompletionEvent>& execution_completion)
		: config_(config)
		, database_(database)
		, ordered_batch_output_(ordered_batch_output)
		, execution_completion_(execution_completion)
		, batch_store_(database, false)
		, state_store_(database, true)
		, block_store_(database, false)
	{
	}

	bool tryPushCompletion(const ExecutionCompletionEvent& event)
	{
		if (!execution_completion_.push(event))
		{
			return false;
		}
		stats_.completions_emitted.fetch_add(1, std::memory_order_relaxed);
		return true;
	}

	void enqueueCompletion(const ExecutionCompletionEvent& event)
	{
		if (!tryPushCompletion(event))
		{
			pending_completions_.push_back(event);
		}
	}

	bool flushCompletions()
	{
		bool did_work = false;
		while (!pending_completions_.empty())
		{
			if (!tryPushCompletion(pending_completions_.front()))
			{
				break;
			}
			pending_completions_.pop_front();
			did_work = true;
		}
		return did_work;
	}

	void failBlock(std::uint64_t height, ErrorCode code)
	{
		fatal_.store(true, std::memory_order_release);
		stats_.execution_failures.fetch_add(1, std::memory_order_relaxed);
		enqueueCompletion(ExecutionCompletionEvent{height, Hash{}, code});
		current_outputs_.clear();
		pending_updates_.clear();
		current_height_ = 0;
		current_timestamp_ = 0;
	}

	Result<AccountState> effectiveState(const PublicKey& public_key)
	{
		const auto pending_it = pending_updates_.find(public_key);
		if (pending_it != pending_updates_.end())
		{
			return pending_it->second;
		}
		const auto cache_it = account_cache_.find(public_key);
		if (cache_it != account_cache_.end())
		{
			return cache_it->second;
		}
		const auto loaded = state_store_.getAccount(public_key);
		if (!loaded)
		{
			return makeError(loaded.error().code(), loaded.error().message());
		}
		account_cache_.emplace(public_key, *loaded);
		return *loaded;
	}

	Result<bool> applyTransaction(const Transaction& transaction)
	{
		const auto sender_result = effectiveState(transaction.sender);
		if (!sender_result)
		{
			return makeError(
				sender_result.error().code(),
				sender_result.error().message());
		}
		AccountState sender = *sender_result;
		if (sender.nonce == std::numeric_limits<std::uint64_t>::max()
			|| transaction.nonce != sender.nonce
			|| sender.balance < transaction.amount)
		{
			return false;
		}
		if (transaction.sender == transaction.recipient)
		{
			sender.nonce += 1;
			pending_updates_[transaction.sender] = sender;
			return true;
		}
		const auto recipient_result = effectiveState(transaction.recipient);
		if (!recipient_result)
		{
			return makeError(
				recipient_result.error().code(),
				recipient_result.error().message());
		}
		AccountState recipient = *recipient_result;
		if (recipient.balance
			> std::numeric_limits<std::uint64_t>::max() - transaction.amount)
		{
			return false;
		}
		sender.balance -= transaction.amount;
		sender.nonce += 1;
		recipient.balance += transaction.amount;
		pending_updates_[transaction.sender] = sender;
		pending_updates_[transaction.recipient] = recipient;
		return true;
	}

	void processOutput(const OrderedBatchOutput& output)
	{
		if (output.block_height == 0)
		{
			failBlock(output.block_height, ErrorCode::invalid_argument);
			return;
		}
		if (output.block_height <= last_committed_height_)
		{
			return;
		}
		if ((output.flags
				& ~static_cast<std::uint8_t>(OrderedOutputFlags::last_in_block))
			!= 0)
		{
			failBlock(output.block_height, ErrorCode::protocol_error);
			return;
		}
		if (current_outputs_.empty())
		{
			if (output.block_height != last_committed_height_ + 1)
			{
				failBlock(output.block_height, ErrorCode::invalid_state);
				return;
			}
			current_height_ = output.block_height;
			current_timestamp_ = output.timestamp;
		}
		else if (output.block_height != current_height_)
		{
			failBlock(output.block_height, ErrorCode::invalid_state);
			return;
		}
		current_outputs_.push_back(output);
		if ((output.flags
				& static_cast<std::uint8_t>(OrderedOutputFlags::last_in_block))
			!= 0)
		{
			executeCurrentBlock();
		}
	}

	void executeCurrentBlock()
	{
		pending_updates_.clear();
		std::vector<OrderedBatchRef> refs;
		refs.reserve(current_outputs_.size());
		std::vector<TransactionOutcome> outcomes;
		std::uint64_t applied = 0;
		std::uint64_t rejected = 0;

		for (const auto& output : current_outputs_)
		{
			refs.push_back(OrderedBatchRef{output.batch.id, output.batch.hash});
			const auto batch_result = batch_store_.get(output.batch.hash);
			if (!batch_result)
			{
				failBlock(current_height_, batch_result.error().code());
				return;
			}
			const Batch& batch = *batch_result;
			if (batch.descriptor.id != output.batch.id
				|| !(batch.descriptor.hash == output.batch.hash))
			{
				failBlock(current_height_, ErrorCode::corruption);
				return;
			}
			const Status valid =
				validateBatch(batch, config_.worker.max_batch_size);
			if (!valid)
			{
				failBlock(current_height_, valid.code());
				return;
			}
			for (std::uint32_t i = 0; i < batch.descriptor.transaction_count; ++i)
			{
				const std::size_t offset =
					static_cast<std::size_t>(i) * kTransactionSerializedSize;
				const std::span<const std::byte> tx_bytes(
					batch.serialized_transactions.data() + offset,
					kTransactionSerializedSize);
				const auto tx_id = sha256(tx_bytes);
				if (!tx_id)
				{
					failBlock(current_height_, tx_id.error().code());
					return;
				}
				const auto transaction = deserializeTransaction(tx_bytes);
				if (!transaction || !verifyTransactionSignature(*transaction).ok())
				{
					++rejected;
					outcomes.push_back(TransactionOutcome{*tx_id, false});
					continue;
				}
				const auto result = applyTransaction(*transaction);
				if (!result)
				{
					failBlock(current_height_, result.error().code());
					return;
				}
				outcomes.push_back(TransactionOutcome{*tx_id, *result});
				if (*result)
				{
					++applied;
				}
				else
				{
					++rejected;
				}
			}
		}

		const auto persisted_accounts = state_store_.loadAllAccounts();
		if (!persisted_accounts)
		{
			failBlock(current_height_, persisted_accounts.error().code());
			return;
		}
		std::map<PublicKey, AccountState> merged_state;
		for (const auto& [public_key, state] : *persisted_accounts)
		{
			merged_state[public_key] = state;
		}
		for (const auto& [public_key, state] : pending_updates_)
		{
			merged_state[public_key] = state;
		}

		std::vector<AccountUpdate> updates;
		updates.reserve(pending_updates_.size());
		for (const auto& [public_key, state] : pending_updates_)
		{
			updates.push_back(AccountUpdate{public_key, state});
		}

		Block block{};
		block.height = current_height_;
		block.previous_hash = last_committed_hash_;
		block.timestamp = current_timestamp_;
		block.batches = std::move(refs);
		block.state_root = computeStateRoot(merged_state);
		block.hash = computeBlockHash(block);

		const Status committed = state_store_.commitBlock(block, updates, outcomes);
		if (!committed)
		{
			failBlock(current_height_, committed.code());
			return;
		}

		for (const auto& [public_key, state] : pending_updates_)
		{
			account_cache_[public_key] = state;
		}
		last_committed_height_ = block.height;
		last_committed_hash_ = block.hash;
		stats_.blocks_executed.fetch_add(1, std::memory_order_relaxed);
		stats_.batches_executed.fetch_add(
			static_cast<std::uint64_t>(current_outputs_.size()),
			std::memory_order_relaxed);
		stats_.transactions_applied.fetch_add(applied, std::memory_order_relaxed);
		stats_.transactions_rejected.fetch_add(rejected, std::memory_order_relaxed);
		stats_.last_committed_height.store(
			last_committed_height_,
			std::memory_order_relaxed);
		enqueueCompletion(ExecutionCompletionEvent{
			block.height,
			block.hash,
			ErrorCode::ok});
		current_outputs_.clear();
		pending_updates_.clear();
		current_height_ = 0;
		current_timestamp_ = 0;
	}

	Status recover()
	{
		if (started_ || running_.load(std::memory_order_acquire))
		{
			return Status::error(
				ErrorCode::invalid_state,
				"cannot recover while Execution is running");
		}

		auto latest_height = block_store_.getLatestHeight();
		std::uint64_t height = 0;
		if (latest_height)
		{
			height = *latest_height;
		}
		else if (latest_height.error().code() != ErrorCode::not_found)
		{
			return latest_height.error();
		}

		Hash latest_hash{};
		std::map<PublicKey, AccountState> account_map;
		if (height > 0)
		{
			const auto latest_block = block_store_.get(height);
			if (!latest_block)
			{
				return latest_block.error();
			}
			const auto metadata_hash = block_store_.getLatestHash();
			if (!metadata_hash)
			{
				return metadata_hash.error();
			}
			if (latest_block->height != height
				|| !(latest_block->hash == *metadata_hash)
				|| !(computeBlockHash(*latest_block) == latest_block->hash))
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted latest block is inconsistent");
			}
			if (height > 1)
			{
				const auto previous = block_store_.get(height - 1);
				if (!previous)
				{
					return previous.error();
				}
				if (!(latest_block->previous_hash == previous->hash))
				{
					return Status::error(
						ErrorCode::corruption,
						"persisted block chain hash mismatch");
				}
			}
			const auto accounts = state_store_.loadAllAccounts();
			if (!accounts)
			{
				return accounts.error();
			}
			for (const auto& [public_key, state] : *accounts)
			{
				account_map[public_key] = state;
			}
			if (!(computeStateRoot(account_map) == latest_block->state_root))
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted state root does not match finalized accounts");
			}
			latest_hash = latest_block->hash;
		}
		else
		{
			const auto accounts = state_store_.loadAllAccounts();
			if (!accounts)
			{
				return accounts.error();
			}
			if (!accounts->empty())
			{
				return Status::error(
					ErrorCode::corruption,
					"account state exists without a committed block");
			}
		}

		account_cache_.clear();
		for (const auto& [public_key, state] : account_map)
		{
			account_cache_.emplace(public_key, state);
		}
		pending_updates_.clear();
		current_outputs_.clear();
		current_height_ = 0;
		current_timestamp_ = 0;
		last_committed_height_ = height;
		last_committed_hash_ = latest_hash;
		pending_completions_.clear();
		stats_.last_committed_height.store(height, std::memory_order_relaxed);
		fatal_.store(false, std::memory_order_release);
		initialized_ = true;
		return Status::success();
	}

	void threadMain()
	{
		applyThreadCpuAffinity(config_.execution.execution_cpu);
		while (!stop_requested_.load(std::memory_order_acquire))
		{
			bool did_work = flushCompletions();
			if (!fatal_.load(std::memory_order_acquire))
			{
				OrderedBatchOutput output{};
				std::size_t budget = 64;
				while (budget > 0
					&& !fatal_.load(std::memory_order_acquire)
					&& ordered_batch_output_.pop(output))
				{
					--budget;
					did_work = true;
					processOutput(output);
				}
			}
			if (fatal_.load(std::memory_order_acquire))
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			else if (!config_.execution.busy_polling && !did_work)
			{
				std::this_thread::yield();
			}
		}
	}

	Status start()
	{
		if (started_)
		{
			return Status::error(
				ErrorCode::invalid_state,
				"Execution already started");
		}
		if (!initialized_)
		{
			const Status recovered = recover();
			if (!recovered)
			{
				return recovered;
			}
		}
		stop_requested_.store(false, std::memory_order_release);
		started_ = true;
		running_.store(true, std::memory_order_release);
		try
		{
			thread_ = std::thread(&Impl::threadMain, this);
		}
		catch (const std::exception& error)
		{
			running_.store(false, std::memory_order_release);
			started_ = false;
			return Status::error(
				ErrorCode::invalid_state,
				std::string("failed to start Execution thread: ") + error.what());
		}
		return Status::success();
	}

	void stop()
	{
		if (!started_)
		{
			return;
		}
		stop_requested_.store(true, std::memory_order_release);
		if (thread_.joinable())
		{
			thread_.join();
		}
		started_ = false;
		running_.store(false, std::memory_order_release);
	}
};

ExecutionNode::ExecutionNode(
	const ValidatorConfig& config,
	Database& database,
	BoundedSPSCRing<OrderedBatchOutput>& ordered_batch_output,
	BoundedSPSCRing<ExecutionCompletionEvent>& execution_completion)
	: impl_(std::make_unique<Impl>(
		  config,
		  database,
		  ordered_batch_output,
		  execution_completion))
{
}

ExecutionNode::~ExecutionNode()
{
	if (impl_)
	{
		impl_->stop();
	}
}

Result<std::unique_ptr<ExecutionNode>> ExecutionNode::create(
	const ValidatorConfig& config,
	Database& database,
	BoundedSPSCRing<OrderedBatchOutput>& ordered_batch_output,
	BoundedSPSCRing<ExecutionCompletionEvent>& execution_completion)
{
	if (!config.isValid())
	{
		return makeError(
			ErrorCode::invalid_argument,
			"invalid validator configuration for Execution");
	}
	std::unique_ptr<ExecutionNode> node(new ExecutionNode(
		config,
		database,
		ordered_batch_output,
		execution_completion));
	return node;
}

Status ExecutionNode::recover()
{
	return impl_->recover();
}

Status ExecutionNode::start()
{
	return impl_->start();
}

void ExecutionNode::stop()
{
	impl_->stop();
}

bool ExecutionNode::running() const noexcept
{
	return impl_->running_.load(std::memory_order_acquire);
}

bool ExecutionNode::failed() const noexcept
{
	return impl_->fatal_.load(std::memory_order_acquire);
}

ExecutionStats& ExecutionNode::stats() noexcept
{
	return impl_->stats_;
}

const ExecutionStats& ExecutionNode::stats() const noexcept
{
	return impl_->stats_;
}

} // namespace catena::validator
