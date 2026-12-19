#include "../common/bench_utils.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <vector>

#include "validator/core/crypto.hpp"
#include "validator/primary/bullshark.hpp"
#include "validator/primary/consensus.hpp"
#include "validator/primary/dag.hpp"

using namespace catena::validator;
using namespace catena::benchmarks;

namespace {

Hash makeBenchHash(std::uint64_t value)
{
	Hash hash{};
	hash.bytes.fill(0);
	for (std::size_t i = 0; i < 8U; ++i)
	{
		hash.bytes[i] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
	}
	return hash;
}

std::vector<SigningKey> makeKeys(std::size_t count)
{
	std::vector<SigningKey> keys;
	keys.reserve(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		std::array<std::uint8_t, 32> seed{};
		seed.fill(static_cast<std::uint8_t>(i + 1U));
		auto key = SigningKey::fromSeed(seed);
		if (!key)
		{
			return {};
		}
		keys.push_back(*key);
	}
	return keys;
}

std::map<ValidatorId, PublicKey> makeCommittee(const std::vector<SigningKey>& keys)
{
	return makeCommitteeKeys(keys);
}

Header makeHeader(
	std::uint64_t round,
	std::vector<Hash> parents,
	std::vector<BatchDescriptor> batches,
	const SigningKey& key)
{
	Header header{};
	header.version = kConsensusProtocolVersion;
	header.author = 0;
	header.round = round;
	header.timestamp = 1000 + round;
	header.parents = std::move(parents);
	header.batches = std::move(batches);
	const auto signed_status = signHeader(header, key);
	if (!signed_status.ok())
	{
		return {};
	}
	return header;
}

Certificate makeCertificate(
	const Header& header,
	const std::vector<SigningKey>& keys,
	std::size_t signer_count)
{
	Certificate certificate{};
	certificate.header = header;
	const std::size_t count = std::min(signer_count, keys.size());
	for (std::size_t i = 0; i < count; ++i)
	{
		auto vote = createVote(header, static_cast<ValidatorId>(i), keys[i]);
		if (!vote)
		{
			return {};
		}
		certificate.signatures.push_back(
			SignatureEntry{static_cast<ValidatorId>(i), vote->signature});
	}
	const auto finalized = finalizeCertificate(certificate);
	if (!finalized)
	{
		return {};
	}
	return certificate;
}

Certificate makeStructuralCertificate(
	std::uint64_t round,
	ValidatorId author,
	std::vector<Hash> parents,
	std::uint64_t hash_seed)
{
	Certificate certificate{};
	certificate.header.version = kConsensusProtocolVersion;
	certificate.header.author = author;
	certificate.header.round = round;
	certificate.header.parents = std::move(parents);
	certificate.hash = makeBenchHash(hash_seed);
	return certificate;
}

} // namespace

static void BM_HeaderSign(benchmark::State& state)
{
	const auto keys = makeKeys(4);
	if (keys.empty())
	{
		state.SkipWithError("failed to create keys");
		return;
	}
	std::vector<BatchDescriptor> batches;
	for (std::uint64_t i = 1; i <= 16; ++i)
	{
		BatchDescriptor descriptor{};
		descriptor.id = i;
		descriptor.hash = makeBenchHash(i + 100U);
		descriptor.author = 0;
		descriptor.transaction_count = 8;
		descriptor.byte_size = 640;
		batches.push_back(descriptor);
	}
	std::vector<Hash> parents;
	for (std::uint64_t i = 0; i < 4; ++i)
	{
		parents.push_back(makeBenchHash(i + 200U));
	}
	Header header{};
	header.version = kConsensusProtocolVersion;
	header.author = 0;
	header.round = 2;
	header.timestamp = 1234;
	header.batches = std::move(batches);
	header.parents = std::move(parents);
	for (auto _ : state)
	{
		(void)_;
		const auto status = signHeader(header, keys[0]);
		if (!status.ok())
		{
			state.SkipWithError("header signing failed");
			return;
		}
	}
}

static void BM_HeaderValidateAndVerify(benchmark::State& state)
{
	const auto keys = makeKeys(4);
	if (keys.empty())
	{
		state.SkipWithError("failed to create keys");
		return;
	}
	std::vector<BatchDescriptor> batches;
	for (std::uint64_t i = 1; i <= 16; ++i)
	{
		BatchDescriptor descriptor{};
		descriptor.id = i;
		descriptor.hash = makeBenchHash(i + 100U);
		descriptor.author = 0;
		descriptor.transaction_count = 8;
		descriptor.byte_size = 640;
		batches.push_back(descriptor);
	}
	std::vector<Hash> parents;
	for (std::uint64_t i = 0; i < 4; ++i)
	{
		parents.push_back(makeBenchHash(i + 200U));
	}
	const Header header = makeHeader(2, std::move(parents), std::move(batches), keys[0]);
	if (header.digest.isZero())
	{
		state.SkipWithError("failed to sign header");
		return;
	}
	for (auto _ : state)
	{
		(void)_;
		const auto status = verifyHeader(header, keys[0].publicKey(), 4, 3, 64);
		if (!status.ok())
		{
			state.SkipWithError("header verification failed");
			return;
		}
	}
}

static void BM_VoteCreate(benchmark::State& state)
{
	const auto keys = makeKeys(4);
	if (keys.empty())
	{
		state.SkipWithError("failed to create keys");
		return;
	}
	const Header header = makeHeader(1, {}, {}, keys[0]);
	if (header.digest.isZero())
	{
		state.SkipWithError("failed to sign header");
		return;
	}
	for (auto _ : state)
	{
		(void)_;
		const auto vote = createVote(header, 1, keys[1]);
		if (!vote)
		{
			state.SkipWithError("vote creation failed");
			return;
		}
	}
}

static void BM_CertificateValidate(benchmark::State& state)
{
	const auto keys = makeKeys(4);
	if (keys.empty())
	{
		state.SkipWithError("failed to create keys");
		return;
	}
	const auto committee = makeCommittee(keys);
	const Header header = makeHeader(1, {}, {}, keys[0]);
	if (header.digest.isZero())
	{
		state.SkipWithError("failed to sign header");
		return;
	}
	const Certificate certificate = makeCertificate(header, keys, 3);
	if (certificate.hash.isZero())
	{
		state.SkipWithError("failed to create certificate");
		return;
	}
	for (auto _ : state)
	{
		(void)_;
		const auto status = validateCertificate(certificate, committee, 3, 64);
		if (!status.ok())
		{
			state.SkipWithError("certificate validation failed");
			return;
		}
	}
}

static void BM_HeaderEncodeDecode(benchmark::State& state)
{
	const auto keys = makeKeys(4);
	if (keys.empty())
	{
		state.SkipWithError("failed to create keys");
		return;
	}
	std::vector<BatchDescriptor> batches;
	for (std::uint64_t i = 1; i <= 8; ++i)
	{
		BatchDescriptor descriptor{};
		descriptor.id = i;
		descriptor.hash = makeBenchHash(i + 100U);
		descriptor.author = 0;
		descriptor.transaction_count = 8;
		descriptor.byte_size = 640;
		batches.push_back(descriptor);
	}
	std::vector<Hash> parents;
	for (std::uint64_t i = 0; i < 4; ++i)
	{
		parents.push_back(makeBenchHash(i + 200U));
	}
	const Header header = makeHeader(2, std::move(parents), std::move(batches), keys[0]);
	if (header.digest.isZero())
	{
		state.SkipWithError("failed to sign header");
		return;
	}
	for (auto _ : state)
	{
		(void)_;
		const auto encoded = encodeHeader(header);
		if (!encoded)
		{
			state.SkipWithError("header encode failed");
			return;
		}
		const auto decoded = decodeHeader(*encoded);
		if (!decoded)
		{
			state.SkipWithError("header decode failed");
			return;
		}
	}
}

static void BM_CertificateEncodeDecode(benchmark::State& state)
{
	const auto keys = makeKeys(4);
	if (keys.empty())
	{
		state.SkipWithError("failed to create keys");
		return;
	}
	const Header header = makeHeader(1, {}, {}, keys[0]);
	if (header.digest.isZero())
	{
		state.SkipWithError("failed to sign header");
		return;
	}
	const Certificate certificate = makeCertificate(header, keys, 3);
	if (certificate.hash.isZero())
	{
		state.SkipWithError("failed to create certificate");
		return;
	}
	for (auto _ : state)
	{
		(void)_;
		const auto encoded = encodeCertificate(certificate);
		if (!encoded)
		{
			state.SkipWithError("certificate encode failed");
			return;
		}
		const auto decoded = decodeCertificate(*encoded);
		if (!decoded)
		{
			state.SkipWithError("certificate decode failed");
			return;
		}
	}
}

static void BM_DagInsert(benchmark::State& state)
{
	Dag dag{};
	Hash previous{};
	std::uint64_t sequence = 1;
	for (auto _ : state)
	{
		(void)_;
		std::vector<Hash> parents;
		if (sequence > 1U)
		{
			parents.push_back(previous);
		}
		Certificate certificate = makeStructuralCertificate(
			sequence,
			0,
			std::move(parents),
			sequence);
		const auto inserted = dag.insert(certificate);
		if (inserted != DagInsertResult::added)
		{
			state.SkipWithError("dag insert failed");
			return;
		}
		previous = certificate.hash;
		++sequence;
	}
}

static void BM_BullsharkAdvance(benchmark::State& state)
{
	constexpr std::size_t committee_size = 4;
	constexpr std::size_t quorum = 3;
	Dag dag{};
	std::map<std::uint64_t, std::array<Hash, committee_size>> round_hashes;
	for (std::uint64_t round = 1; round <= 5; ++round)
	{
		for (std::size_t author = 0; author < committee_size; ++author)
		{
			std::vector<Hash> parents;
			if (round > 1)
			{
				for (const auto& parent : round_hashes[round - 1])
				{
					parents.push_back(parent);
				}
			}
			Certificate certificate = makeStructuralCertificate(
				round,
				static_cast<ValidatorId>(author),
				std::move(parents),
				(round << 8U) | author);
			round_hashes[round][author] = certificate.hash;
			const auto inserted = dag.insert(certificate);
			if (inserted != DagInsertResult::added)
			{
				state.SkipWithError("failed to build benchmark dag");
				return;
			}
		}
	}
	(void)quorum;
	for (auto _ : state)
	{
		(void)_;
		BullsharkOrderer orderer(committee_size, 1);
		const auto commits = orderer.advance(dag);
		if (commits.size() != 2U)
		{
			state.SkipWithError("unexpected bullshark commit count");
			return;
		}
	}
}

BENCHMARK(BM_HeaderSign)->Iterations(500)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_HeaderValidateAndVerify)->Iterations(500)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_VoteCreate)->Iterations(1000)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_CertificateValidate)->Iterations(200)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_HeaderEncodeDecode)->Iterations(2000)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_CertificateEncodeDecode)->Iterations(2000)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_DagInsert)->Iterations(500)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_BullsharkAdvance)->Iterations(500)->Unit(benchmark::kMicrosecond);

BENCHMARK_MAIN();
