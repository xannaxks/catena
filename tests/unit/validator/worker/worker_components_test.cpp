#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "validator/core/batch.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
#include "validator/worker/batch_builder.hpp"
#include "validator/worker/buffer_pool.hpp"
#include "validator/worker/dissemination_tracker.hpp"

using namespace catena::validator;

namespace {

std::vector<std::byte> makeSerializedTransaction(std::uint64_t nonce)
{
	Transaction tx{};
	tx.sender.bytes.fill(0x11);
	tx.recipient.bytes.fill(0x22);
	tx.amount = 100 + nonce;
	tx.nonce = nonce;
	auto serialized = serializeTransaction(tx);
	EXPECT_TRUE(serialized.has_value());
	return std::move(*serialized);
}

OutboundBatch makeOutboundBatch(
	BatchId id,
	ValidatorId author,
	BufferSlot slot,
	std::uint64_t timestamp = 1234)
{
	Batch batch{};
	batch.descriptor.id = id;
	batch.descriptor.author = author;
	batch.descriptor.transaction_count = 1;
	batch.serialized_transactions = makeSerializedTransaction(id);
	batch.descriptor.byte_size = batch.serialized_transactions.size();
	batch.timestamp = timestamp;
	auto hash = computeBatchHash(batch);
	EXPECT_TRUE(hash.has_value());
	batch.descriptor.hash = *hash;

	OutboundBatch outbound{};
	outbound.batch = batch.descriptor;
	outbound.buffer_slot = slot;
	outbound.payload_length = 100;
	outbound.timestamp = timestamp;
	return outbound;
}

} // namespace

TEST(BufferPool, AcquiresReleasesAndRejectsDoubleRelease)
{
	BufferPool pool(64, 4);
	EXPECT_EQ(pool.slotSize(), 64U);
	EXPECT_EQ(pool.available(), 4U);

	const auto first = pool.acquire();
	const auto second = pool.acquire();
	ASSERT_NE(first, kInvalidBufferSlot);
	ASSERT_NE(second, kInvalidBufferSlot);
	EXPECT_NE(first, second);
	EXPECT_EQ(pool.available(), 2U);
	EXPECT_EQ(pool.buffer(first).size(), 64U);

	pool.release(first);
	EXPECT_EQ(pool.available(), 3U);
	pool.release(first);
	EXPECT_EQ(pool.available(), 3U);
	pool.release(kInvalidBufferSlot);
	pool.release(99);
	EXPECT_EQ(pool.available(), 3U);

	pool.release(second);
	EXPECT_EQ(pool.available(), 4U);
}

TEST(BufferPool, ReturnsInvalidSlotWhenExhausted)
{
	BufferPool pool(32, 2);
	const auto a = pool.acquire();
	const auto b = pool.acquire();
	ASSERT_NE(a, kInvalidBufferSlot);
	ASSERT_NE(b, kInvalidBufferSlot);
	EXPECT_EQ(pool.acquire(), kInvalidBufferSlot);
	pool.release(a);
	const auto c = pool.acquire();
	EXPECT_EQ(c, a);
	pool.release(b);
	pool.release(c);
	EXPECT_EQ(pool.available(), 2U);
}

TEST(BatchBuilder, FinalizesAtCountThresholdAndResets)
{
	BatchBuilder builder(2, 1024, 100);
	const auto tx1 = makeSerializedTransaction(1);
	const auto tx2 = makeSerializedTransaction(2);

	EXPECT_TRUE(builder.empty());
	EXPECT_TRUE(builder.canAdd(tx1.size()));
	ASSERT_TRUE(builder.addTransaction(tx1, 1000).ok());
	EXPECT_FALSE(builder.reachedSizeThreshold());
	EXPECT_FALSE(builder.delayExpired(1000));
	EXPECT_FALSE(builder.delayExpired(1099));
	EXPECT_TRUE(builder.delayExpired(1100));

	ASSERT_TRUE(builder.addTransaction(tx2, 1001).ok());
	EXPECT_TRUE(builder.reachedSizeThreshold());
	EXPECT_EQ(builder.transactionCount(), 2U);
	EXPECT_EQ(builder.byteSize(), tx1.size() + tx2.size());

	auto finalized = builder.finalize(4, 9, 2000);
	ASSERT_TRUE(finalized.has_value());
	EXPECT_EQ(finalized->descriptor.author, 4U);
	EXPECT_EQ(finalized->descriptor.id, 9U);
	EXPECT_EQ(finalized->timestamp, 2000U);
	EXPECT_EQ(finalized->descriptor.transaction_count, 2U);
	EXPECT_EQ(finalized->descriptor.byte_size, tx1.size() + tx2.size());
	EXPECT_EQ(finalized->serialized_transactions.size(), tx1.size() + tx2.size());
	EXPECT_TRUE(validateBatch(*finalized, 1024).ok());

	EXPECT_TRUE(builder.empty());
	EXPECT_EQ(builder.transactionCount(), 0U);
	EXPECT_EQ(builder.byteSize(), 0U);
	EXPECT_FALSE(builder.reachedSizeThreshold());
	EXPECT_FALSE(builder.delayExpired(5000));
}

TEST(BatchBuilder, EnforcesByteLimit)
{
	const auto tx = makeSerializedTransaction(1);
	BatchBuilder builder(100, tx.size() * 2, 10);
	EXPECT_TRUE(builder.canAdd(tx.size()));
	ASSERT_TRUE(builder.addTransaction(tx, 0).ok());
	EXPECT_TRUE(builder.canAdd(tx.size()));
	ASSERT_TRUE(builder.addTransaction(tx, 0).ok());
	EXPECT_FALSE(builder.canAdd(tx.size()));
	EXPECT_TRUE(builder.reachedSizeThreshold());
	EXPECT_FALSE(builder.addTransaction(tx, 0).ok());
	EXPECT_EQ(builder.transactionCount(), 2U);

	builder.reset();
	EXPECT_TRUE(builder.empty());
}

TEST(BatchBuilder, FinalizeEmptyReturnsError)
{
	BatchBuilder builder(4, 1024, 10);
	const auto finalized = builder.finalize(0, 1, 0);
	EXPECT_FALSE(finalized.has_value());
}

TEST(DisseminationTracker, ThresholdRequiresDistinctSuccessfulAcks)
{
	DisseminationTracker tracker(2);
	bool completion_due = false;
	const auto batch = makeOutboundBatch(1, 0, 5);
	ASSERT_TRUE(tracker.add(batch, 1000, completion_due));
	EXPECT_FALSE(completion_due);
	EXPECT_TRUE(tracker.contains(batch.batch.hash));
	EXPECT_FALSE(tracker.isAcked(batch.batch.hash, 1));

	std::uint32_t acknowledged = 0;
	EXPECT_EQ(
		tracker.recordAck(batch.batch.hash, 1, true, acknowledged),
		AckOutcome::counted);
	EXPECT_EQ(acknowledged, 1U);
	EXPECT_TRUE(tracker.isAcked(batch.batch.hash, 1));

	// Duplicate ACK from the same peer does not advance the threshold.
	EXPECT_EQ(
		tracker.recordAck(batch.batch.hash, 1, true, acknowledged),
		AckOutcome::duplicate);
	EXPECT_EQ(acknowledged, 1U);

	// Failed ACK from another peer does not count.
	EXPECT_EQ(
		tracker.recordAck(batch.batch.hash, 2, false, acknowledged),
		AckOutcome::failure);
	EXPECT_EQ(acknowledged, 1U);
	EXPECT_FALSE(tracker.isAcked(batch.batch.hash, 2));

	EXPECT_EQ(
		tracker.recordAck(batch.batch.hash, 2, true, acknowledged),
		AckOutcome::threshold_reached);
	EXPECT_EQ(acknowledged, 2U);
	EXPECT_TRUE(tracker.isAcked(batch.batch.hash, 2));

	// Completion is emitted once.
	EXPECT_EQ(
		tracker.recordAck(batch.batch.hash, 3, true, acknowledged),
		AckOutcome::counted);
}

TEST(DisseminationTracker, ZeroThresholdCompletesImmediately)
{
	DisseminationTracker tracker(0);
	bool completion_due = false;
	const auto batch = makeOutboundBatch(2, 0, 6);
	ASSERT_TRUE(tracker.add(batch, 100, completion_due));
	EXPECT_TRUE(completion_due);
	EXPECT_TRUE(tracker.contains(batch.batch.hash));
}

TEST(DisseminationTracker, RejectsDuplicateBatchAndUnknownAck)
{
	DisseminationTracker tracker(1);
	bool completion_due = false;
	const auto batch = makeOutboundBatch(3, 0, 7);
	ASSERT_TRUE(tracker.add(batch, 0, completion_due));
	EXPECT_FALSE(tracker.add(batch, 0, completion_due));

	std::uint32_t acknowledged = 0;
	Hash unknown{};
	EXPECT_EQ(
		tracker.recordAck(unknown, 1, true, acknowledged),
		AckOutcome::unknown_batch);
}

TEST(DisseminationTracker, RetriesAndRemoval)
{
	DisseminationTracker tracker(1);
	bool completion_due = false;
	const auto batch = makeOutboundBatch(4, 0, 8);
	ASSERT_TRUE(tracker.add(batch, 1000, completion_due));

	EXPECT_TRUE(tracker.collectRetryCandidates(1099, 100).empty());
	const auto due = tracker.collectRetryCandidates(1100, 100);
	ASSERT_EQ(due.size(), 1U);
	ASSERT_NE(due.front(), nullptr);
	EXPECT_EQ(due.front()->retries, 0U);

	EXPECT_EQ(tracker.markRetried(batch.batch.hash, 1100), 1U);
	EXPECT_TRUE(tracker.collectRetryCandidates(1100, 100).empty());
	const auto due_again = tracker.collectRetryCandidates(1200, 100);
	ASSERT_EQ(due_again.size(), 1U);
	EXPECT_EQ(due_again.front()->retries, 1U);

	tracker.remove(batch.batch.hash);
	EXPECT_FALSE(tracker.contains(batch.batch.hash));
}
