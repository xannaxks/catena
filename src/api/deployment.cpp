#include "api/deployment.hpp"

#include <charconv>
#include <map>
#include <string>

#include "api/json.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/validator_node.hpp"

namespace catena::api {

namespace {

using validator::ErrorCode;
using validator::Hash;
using validator::PublicKey;
using validator::Result;
using validator::Status;
using validator::ValidatorNode;

int hexNibble(char value)
{
	if (value >= '0' && value <= '9')
	{
		return value - '0';
	}
	if (value >= 'a' && value <= 'f')
	{
		return value - 'a' + 10;
	}
	if (value >= 'A' && value <= 'F')
	{
		return value - 'A' + 10;
	}
	return -1;
}

bool parsePublicKey(std::string_view text, PublicKey& key)
{
	if (text.size() != validator::kPublicKeySize * 2U)
	{
		return false;
	}
	PublicKey parsed{};
	for (std::size_t i = 0; i < validator::kPublicKeySize; ++i)
	{
		const int high = hexNibble(text[2U * i]);
		const int low = hexNibble(text[2U * i + 1U]);
		if (high < 0 || low < 0)
		{
			return false;
		}
		parsed.bytes[i] = static_cast<std::uint8_t>((high << 4) | low);
	}
	if (parsed.isZero())
	{
		return false;
	}
	key = parsed;
	return true;
}

bool parseU64(std::string_view text, std::uint64_t& value)
{
	if (text.empty())
	{
		return false;
	}
	std::uint64_t parsed = 0;
	const auto* end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, parsed, 10);
	if (result.ec != std::errc{} || result.ptr != end)
	{
		return false;
	}
	value = parsed;
	return true;
}

} // namespace

Result<GenesisSpec> parseGenesisSpec(std::string_view json)
{
	auto parsed = JsonValue::parse(json);
	if (!parsed || !parsed->isObject())
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"genesis file must contain a JSON object");
	}

	const auto* timestamp_value = parsed->member("timestamp");
	if (timestamp_value == nullptr || !timestamp_value->isNumber())
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"genesis timestamp must be a JSON number");
	}
	GenesisSpec spec{};
	if (!parseU64(timestamp_value->numberRaw(), spec.timestamp))
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"genesis timestamp must be an unsigned 64-bit integer");
	}

	const auto* allocations_value = parsed->member("allocations");
	if (allocations_value == nullptr || !allocations_value->isArray())
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"genesis allocations must be a JSON array");
	}

	std::map<PublicKey, bool> seen;
	for (const auto& item : allocations_value->arrayItems())
	{
		if (!item.isObject())
		{
			return validator::makeError(
				ErrorCode::invalid_argument,
				"genesis allocation entries must be objects");
		}
		const auto* public_key_value = item.member("publicKey");
		const auto* balance_value = item.member("balance");
		if (public_key_value == nullptr || !public_key_value->isString()
			|| balance_value == nullptr || !balance_value->isString())
		{
			return validator::makeError(
				ErrorCode::invalid_argument,
				"genesis allocations require publicKey and balance strings");
		}
		GenesisAllocation allocation{};
		if (!parsePublicKey(public_key_value->stringValue(), allocation.public_key))
		{
			return validator::makeError(
				ErrorCode::invalid_argument,
				"genesis allocation publicKey must be non-zero 32-byte hex");
		}
		if (!parseU64(balance_value->stringValue(), allocation.balance))
		{
			return validator::makeError(
				ErrorCode::invalid_argument,
				"genesis allocation balance must be a decimal u64 string");
		}
		if (seen.contains(allocation.public_key))
		{
			return validator::makeError(
				ErrorCode::invalid_argument,
				"genesis allocations contain duplicate public keys");
		}
		seen.emplace(allocation.public_key, true);
		spec.allocations.push_back(allocation);
	}
	return spec;
}

Status commitGenesisBlock(ValidatorNode& node, const GenesisSpec& spec)
{
	validator::BlockStore blocks(node.database(), true);
	const auto latest = blocks.getLatestHeight();
	if (latest)
	{
		return Status::success();
	}
	if (latest.error().code() != ErrorCode::not_found)
	{
		return Status::error(
			latest.error().code(),
			"failed to read latest block height: " + latest.error().message());
	}

	std::map<PublicKey, validator::AccountState> state;
	std::vector<validator::AccountUpdate> updates;
	updates.reserve(spec.allocations.size());
	for (const auto& allocation : spec.allocations)
	{
		const validator::AccountState account{allocation.balance, 0};
		state[allocation.public_key] = account;
		updates.push_back(validator::AccountUpdate{allocation.public_key, account});
	}

	validator::Block genesis{};
	genesis.height = 1;
	genesis.previous_hash = Hash{};
	genesis.timestamp = spec.timestamp;
	genesis.state_root = validator::computeStateRoot(state);
	genesis.hash = validator::computeBlockHash(genesis);

	validator::StateStore store(node.database(), true);
	return store.commitBlock(genesis, updates);
}

Status commitDevFaucetGenesis(
	ValidatorNode& node,
	const PublicKey& faucet_public_key,
	std::uint64_t allocation,
	std::uint64_t timestamp)
{
	GenesisSpec spec{};
	spec.timestamp = timestamp;
	spec.allocations.push_back(GenesisAllocation{faucet_public_key, allocation});
	return commitGenesisBlock(node, spec);
}

} // namespace catena::api
