#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "validator/core/types.hpp"

namespace catena::test {

class TempDirectory {
public:
	TempDirectory()
	{
		static std::atomic<std::uint64_t> counter{0};
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		const auto id = counter.fetch_add(1);
		path_ = std::filesystem::temp_directory_path()
			/ ("catena_test_" + std::to_string(stamp) + "_" + std::to_string(id));
		std::filesystem::create_directories(path_);
	}

	~TempDirectory()
	{
		std::error_code ec;
		std::filesystem::remove_all(path_, ec);
	}

	TempDirectory(const TempDirectory&) = delete;
	TempDirectory& operator=(const TempDirectory&) = delete;

	[[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
	[[nodiscard]] std::string string() const { return path_.string(); }

private:
	std::filesystem::path path_;
};

inline catena::validator::Hash makeHash(std::uint8_t seed)
{
	catena::validator::Hash hash{};
	hash.bytes.fill(seed);
	hash.bytes[0] = static_cast<std::uint8_t>(seed ^ 0x5AU);
	hash.bytes[31] = static_cast<std::uint8_t>(seed + 1U);
	return hash;
}

inline catena::validator::PublicKey makePublicKey(std::uint8_t seed)
{
	catena::validator::PublicKey key{};
	key.bytes.fill(seed);
	key.bytes[0] = static_cast<std::uint8_t>(seed ^ 0xA5U);
	return key;
}

inline catena::validator::Batch makeBatch(std::uint8_t seed, std::size_t transaction_count = 2)
{
	using namespace catena::validator;
	Batch batch{};
	batch.descriptor.id = static_cast<BatchId>(seed) + 100U;
	batch.descriptor.hash = makeHash(seed);
	batch.descriptor.author = static_cast<ValidatorId>(seed % 4U);
	batch.descriptor.transaction_count = static_cast<std::uint32_t>(transaction_count);
	batch.descriptor.byte_size = transaction_count * kTransactionSerializedSize;
	batch.timestamp = 1000U + seed;
	batch.serialized_transactions.resize(batch.descriptor.byte_size);
	for (std::size_t i = 0; i < batch.serialized_transactions.size(); ++i)
	{
		batch.serialized_transactions[i] = static_cast<std::byte>((seed + i) & 0xFFU);
	}
	return batch;
}

inline catena::validator::Block makeBlock(
	std::uint64_t height,
	const catena::validator::Hash& previous_hash,
	std::uint8_t seed)
{
	using namespace catena::validator;
	Block block{};
	block.height = height;
	block.hash = makeHash(seed);
	block.previous_hash = previous_hash;
	block.timestamp = 2000U + height;
	block.state_root = makeHash(static_cast<std::uint8_t>(seed ^ 0x33U));
	block.batches.push_back(OrderedBatchRef{BatchId{height}, makeHash(seed)});
	return block;
}

} // namespace catena::test
