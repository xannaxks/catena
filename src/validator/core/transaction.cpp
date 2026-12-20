#include "validator/core/transaction.hpp"

#include <cstring>
#include <string>

namespace catena::validator {

Result<std::vector<std::byte>> serializeTransactionBody(const Transaction& transaction)
{
	std::vector<std::byte> bytes(kTransactionBodySize);
	auto* out = reinterpret_cast<std::uint8_t*>(bytes.data());
	std::memcpy(out, transaction.sender.bytes.data(), kPublicKeySize);
	out += kPublicKeySize;
	std::memcpy(out, transaction.recipient.bytes.data(), kPublicKeySize);
	out += kPublicKeySize;
	for (int shift = 56; shift >= 0; shift -= 8)
	{
		*out++ = static_cast<std::uint8_t>((transaction.amount >> shift) & 0xFFU);
	}
	for (int shift = 56; shift >= 0; shift -= 8)
	{
		*out++ = static_cast<std::uint8_t>((transaction.nonce >> shift) & 0xFFU);
	}
	return bytes;
}

Result<std::vector<std::byte>> serializeTransaction(const Transaction& transaction)
{
	const auto body = serializeTransactionBody(transaction);
	if (!body)
	{
		return std::unexpected(body.error());
	}
	std::vector<std::byte> bytes;
	bytes.reserve(kTransactionSerializedSize);
	bytes.insert(bytes.end(), body->begin(), body->end());
	for (const auto value : transaction.signature)
	{
		bytes.push_back(static_cast<std::byte>(value));
	}
	return bytes;
}

Result<Transaction> deserializeTransaction(std::span<const std::byte> bytes)
{
	if (bytes.size() != kTransactionSerializedSize)
	{
		return makeError(
			ErrorCode::invalid_argument,
			"transaction must be exactly "
				+ std::to_string(kTransactionSerializedSize) + " bytes");
	}
	const auto* in = reinterpret_cast<const std::uint8_t*>(bytes.data());
	Transaction transaction{};
	std::memcpy(transaction.sender.bytes.data(), in, kPublicKeySize);
	in += kPublicKeySize;
	std::memcpy(transaction.recipient.bytes.data(), in, kPublicKeySize);
	in += kPublicKeySize;
	std::uint64_t amount = 0;
	for (int i = 0; i < 8; ++i)
	{
		amount = (amount << 8U) | in[i];
	}
	in += 8;
	std::uint64_t nonce = 0;
	for (int i = 0; i < 8; ++i)
	{
		nonce = (nonce << 8U) | in[i];
	}
	in += 8;
	transaction.amount = amount;
	transaction.nonce = nonce;
	std::memcpy(transaction.signature.data(), in, kSignatureSize);
	return transaction;
}

Result<std::vector<std::byte>> transactionSigningPayload(const Transaction& transaction)
{
	const auto body = serializeTransactionBody(transaction);
	if (!body)
	{
		return std::unexpected(body.error());
	}
	std::vector<std::byte> payload;
	payload.reserve(kTransactionSignatureDomain.size() + body->size());
	payload.insert(
		payload.end(),
		reinterpret_cast<const std::byte*>(kTransactionSignatureDomain.data()),
		reinterpret_cast<const std::byte*>(kTransactionSignatureDomain.data())
			+ kTransactionSignatureDomain.size());
	payload.insert(payload.end(), body->begin(), body->end());
	return payload;
}

Status signTransaction(const SigningKey& signing_key, Transaction& transaction)
{
	if (!(signing_key.publicKey() == transaction.sender))
	{
		return Status::error(
			ErrorCode::invalid_argument,
			"signing key does not match transaction sender");
	}
	const auto payload = transactionSigningPayload(transaction);
	if (!payload)
	{
		return payload.error();
	}
	const auto signature = signing_key.sign(*payload);
	if (!signature)
	{
		return signature.error();
	}
	transaction.signature = *signature;
	return Status::success();
}

Status verifyTransactionSignature(const Transaction& transaction)
{
	const auto payload = transactionSigningPayload(transaction);
	if (!payload)
	{
		return payload.error();
	}
	return verifySignature(
		transaction.sender,
		*payload,
		transaction.signature);
}

} // namespace catena::validator
