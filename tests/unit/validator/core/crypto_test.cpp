#include <gtest/gtest.h>

#include <array>
#include <string>

#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
#include "../storage/storage_test_utils.hpp"

using namespace catena::validator;
using catena::test::TempDirectory;

TEST(Crypto, Sha256KnownVector) {
	const auto hash = sha256(std::string_view{"abc"});
	ASSERT_TRUE(hash.has_value());
	EXPECT_EQ(
		toHex(hash->bytes),
		"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Crypto, SignAndVerifyRoundTrip) {
	std::array<std::uint8_t, 32> seed{};
	for (std::size_t i = 0; i < seed.size(); ++i)
	{
		seed[i] = static_cast<std::uint8_t>(i + 1);
	}
	auto key = SigningKey::fromSeed(seed);
	ASSERT_TRUE(key.has_value());
	EXPECT_FALSE(key->publicKey().isZero());

	const std::string message = "catena-consensus";
	const auto signature = key->sign(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(message.data()), message.size()));
	ASSERT_TRUE(signature.has_value());
	EXPECT_TRUE(verifySignature(
		key->publicKey(),
		std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(message.data()), message.size()),
		*signature).ok());

	const std::string tampered = "catena-consensuz";
	EXPECT_FALSE(verifySignature(
		key->publicKey(),
		std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(tampered.data()), tampered.size()),
		*signature).ok());

	auto other = SigningKey::generate();
	ASSERT_TRUE(other.has_value());
	EXPECT_FALSE(verifySignature(
		other->publicKey(),
		std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(message.data()), message.size()),
		*signature).ok());
}

TEST(Crypto, SaveLoadKeyFile) {
	TempDirectory dir;
	auto key = SigningKey::generate();
	ASSERT_TRUE(key.has_value());
	const auto path = dir.string() + "/validator.key";
	ASSERT_TRUE(key->saveToFile(path).ok());

	auto loaded = SigningKey::loadFromFile(path);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->publicKey(), key->publicKey());

	const auto missing = SigningKey::loadFromFile(dir.string() + "/missing.key");
	ASSERT_FALSE(missing.has_value());
	EXPECT_EQ(missing.error().code(), ErrorCode::not_found);
}

TEST(TransactionCodec, RoundTrip) {
	Transaction transaction{};
	transaction.sender.bytes.fill(0x11);
	transaction.recipient.bytes.fill(0x22);
	transaction.amount = 123456789;
	transaction.nonce = 7;
	const auto encoded = serializeTransaction(transaction);
	ASSERT_TRUE(encoded.has_value());
	ASSERT_EQ(encoded->size(), kTransactionSerializedSize);
	const auto decoded = deserializeTransaction(*encoded);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(decoded->sender, transaction.sender);
	EXPECT_EQ(decoded->recipient, transaction.recipient);
	EXPECT_EQ(decoded->amount, transaction.amount);
	EXPECT_EQ(decoded->nonce, transaction.nonce);
}

TEST(TransactionCodec, RejectsWrongLength) {
	const std::array<std::byte, 10> bytes{};
	const auto decoded = deserializeTransaction(bytes);
	ASSERT_FALSE(decoded.has_value());
	EXPECT_EQ(decoded.error().code(), ErrorCode::invalid_argument);
}
