#include "validator/core/transaction.hpp"

#include <cstring>

namespace catena::validator {

Result<std::vector<std::byte>> serializeTransaction(const Transaction& transaction)
{
	std::vector<std::byte> bytes(kTransactionSerializedSize);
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

Result<Transaction> deserializeTransaction(std::span<const std::byte> bytes)
{
	if (bytes.size() != kTransactionSerializedSize)
	{
		return makeError(ErrorCode::invalid_argument, "transaction must be exactly 80 bytes");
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
	transaction.amount = amount;
	transaction.nonce = nonce;
	return transaction;
}

} // namespace catena::validator
