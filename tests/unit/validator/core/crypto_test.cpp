#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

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
	transaction.signature.fill(0x33);
	const auto encoded = serializeTransaction(transaction);
	ASSERT_TRUE(encoded.has_value());
	ASSERT_EQ(encoded->size(), kTransactionSerializedSize);
	ASSERT_EQ(kTransactionSerializedSize, 144U);
	const auto decoded = deserializeTransaction(*encoded);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(decoded->sender, transaction.sender);
	EXPECT_EQ(decoded->recipient, transaction.recipient);
	EXPECT_EQ(decoded->amount, transaction.amount);
	EXPECT_EQ(decoded->nonce, transaction.nonce);
	EXPECT_EQ(decoded->signature, transaction.signature);
}

TEST(TransactionCodec, RejectsWrongLength) {
	const std::array<std::byte, 10> bytes{};
	const auto decoded = deserializeTransaction(bytes);
	ASSERT_FALSE(decoded.has_value());
	EXPECT_EQ(decoded.error().code(), ErrorCode::invalid_argument);

	std::array<std::byte, kTransactionBodySize> legacy{};
	EXPECT_FALSE(deserializeTransaction(legacy).has_value());
}

TEST(TransactionCodec, SignAndVerifyRoundTrip) {
	std::array<std::uint8_t, 32> seed{};
	for (std::size_t i = 0; i < seed.size(); ++i)
	{
		seed[i] = static_cast<std::uint8_t>(i + 1);
	}
	auto key = SigningKey::fromSeed(seed);
	ASSERT_TRUE(key.has_value());

	Transaction transaction{};
	transaction.sender = key->publicKey();
	transaction.recipient.bytes.fill(0x22);
	transaction.amount = 1000;
	transaction.nonce = 9;
	ASSERT_TRUE(signTransaction(*key, transaction).ok());
	EXPECT_TRUE(verifyTransactionSignature(transaction).ok());

	transaction.amount = 1001;
	EXPECT_FALSE(verifyTransactionSignature(transaction).ok());
	EXPECT_TRUE(signTransaction(*key, transaction).ok());
	EXPECT_TRUE(verifyTransactionSignature(transaction).ok());

	Transaction other = transaction;
	other.sender.bytes.fill(0x55);
	EXPECT_FALSE(verifyTransactionSignature(other).ok());
}

TEST(TransactionCodec, SigningKeyMustMatchSender) {
	std::array<std::uint8_t, 32> seed{};
	seed.fill(0x42);
	auto key = SigningKey::fromSeed(seed);
	ASSERT_TRUE(key.has_value());
	Transaction transaction{};
	transaction.sender.bytes.fill(0x01);
	const Status status = signTransaction(*key, transaction);
	EXPECT_FALSE(status.ok());
	EXPECT_EQ(status.code(), ErrorCode::invalid_argument);
}

TEST(TransactionCodec, CrossImplementationVector)
{
	std::array<std::uint8_t, 32> seed{};
	for (std::size_t i = 0; i < seed.size(); ++i)
	{
		seed[i] = static_cast<std::uint8_t>(i + 1);
	}
	auto key = SigningKey::fromSeed(seed);
	ASSERT_TRUE(key.has_value());
	EXPECT_EQ(
		toHex(key->publicKey().bytes),
		"79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664");

	Transaction transaction{};
	transaction.sender = key->publicKey();
	transaction.recipient.bytes.fill(0x22);
	transaction.amount = 123456789;
	transaction.nonce = 7;
	ASSERT_TRUE(signTransaction(*key, transaction).ok());
	EXPECT_EQ(
		toHex(transaction.signature),
		"fd9bfd38400e5cc03cff9b10a23d61de2f04a189ddcd2a32d4c234efc797b94afd673bea4e6a10c6285ea9bd4b51df778afdc9ed5bcb528f222b60a1561a4a07");

	const auto serialized = serializeTransaction(transaction);
	ASSERT_TRUE(serialized.has_value());
	std::vector<std::uint8_t> serialized_bytes(serialized->size());
	for (std::size_t i = 0; i < serialized->size(); ++i)
	{
		serialized_bytes[i] = static_cast<std::uint8_t>((*serialized)[i]);
	}
	EXPECT_EQ(
		toHex(serialized_bytes),
		"79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664"
		"2222222222222222222222222222222222222222222222222222222222222222"
		"00000000075bcd150000000000000007"
		"fd9bfd38400e5cc03cff9b10a23d61de2f04a189ddcd2a32d4c234efc797b94a"
		"fd673bea4e6a10c6285ea9bd4b51df778afdc9ed5bcb528f222b60a1561a4a07");

	const auto payload = transactionSigningPayload(transaction);
	ASSERT_TRUE(payload.has_value());
	std::vector<std::uint8_t> payload_bytes(payload->size());
	for (std::size_t i = 0; i < payload->size(); ++i)
	{
		payload_bytes[i] = static_cast<std::uint8_t>((*payload)[i]);
	}
	EXPECT_EQ(
		toHex(payload_bytes),
		"636174656e612e7472616e73616374696f6e2e7631"
		"79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664"
		"2222222222222222222222222222222222222222222222222222222222222222"
		"00000000075bcd150000000000000007");
	EXPECT_TRUE(verifyTransactionSignature(transaction).ok());
}
