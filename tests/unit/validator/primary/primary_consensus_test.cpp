#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

#include "validator/core/crypto.hpp"
#include "validator/core/types.hpp"
#include "validator/primary/bullshark.hpp"
#include "validator/primary/consensus.hpp"
#include "validator/primary/dag.hpp"
#include "validator/primary/framing.hpp"
#include "validator/worker/framing.hpp"

namespace catena::validator {
namespace {

Hash makeHash(std::uint8_t seed)
{
	Hash hash{};
	hash.bytes[0] = seed;
	hash.bytes[kHashSize - 1] = static_cast<std::uint8_t>(seed ^ 0x5AU);
	return hash;
}

BatchDescriptor makeDescriptor(std::uint64_t id)
{
	BatchDescriptor descriptor{};
	descriptor.id = id;
	descriptor.hash = makeHash(static_cast<std::uint8_t>(id));
	descriptor.author = 0;
	descriptor.transaction_count = 1;
	descriptor.byte_size = 80;
	return descriptor;
}

std::vector<SigningKey> makeKeys(std::size_t count)
{
	std::vector<SigningKey> keys;
	keys.reserve(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		auto key = SigningKey::generate();
		if (!key)
		{
			ADD_FAILURE() << "failed to generate key";
			return {};
		}
		keys.push_back(*key);
	}
	return keys;
}

std::map<ValidatorId, PublicKey> makeCommittee(const std::vector<SigningKey>& keys)
{
	std::map<ValidatorId, PublicKey> committee;
	for (std::size_t i = 0; i < keys.size(); ++i)
	{
		committee.emplace(static_cast<ValidatorId>(i), keys[i].publicKey());
	}
	return committee;
}

Header makeSignedHeader(
	ValidatorId author,
	std::uint64_t round,
	std::uint64_t timestamp,
	std::vector<Hash> parents,
	std::vector<BatchDescriptor> batches,
	const std::vector<SigningKey>& keys)
{
	Header header{};
	header.version = kConsensusProtocolVersion;
	header.author = author;
	header.round = round;
	header.timestamp = timestamp;
	header.batches = std::move(batches);
	header.parents = std::move(parents);
	if (author >= keys.size())
	{
		ADD_FAILURE() << "author outside key set";
		return header;
	}
	const Status signed_status = signHeader(header, keys[author]);
	EXPECT_TRUE(signed_status.ok()) << signed_status.message();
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
			ADD_FAILURE() << "failed to create vote";
			return certificate;
		}
		certificate.signatures.push_back(
			SignatureEntry{static_cast<ValidatorId>(i), vote->signature});
	}
	const auto finalized = finalizeCertificate(certificate);
	EXPECT_TRUE(finalized.has_value());
	return certificate;
}

Certificate makeDagCertificate(
	std::uint64_t round,
	ValidatorId author,
	std::vector<Hash> parents,
	std::uint64_t timestamp,
	const std::vector<SigningKey>& keys,
	std::size_t quorum)
{
	const Header header = makeSignedHeader(
		author,
		round,
		timestamp,
		std::move(parents),
		{},
		keys);
	return makeCertificate(header, keys, quorum);
}

TEST(PrimaryConsensusTest, HeaderSignVerifyAndTamperDetection)
{
	const auto keys = makeKeys(4);
	ASSERT_EQ(keys.size(), 4U);
	constexpr std::size_t committee_size = 4;
	constexpr std::size_t quorum = 3;

	Header header = makeSignedHeader(
		0,
		1,
		100,
		{},
		{makeDescriptor(1)},
		keys);
	EXPECT_TRUE(validateHeader(header, committee_size, quorum, 8).ok());
	EXPECT_TRUE(verifyHeader(header, keys[0].publicKey(), committee_size, quorum, 8).ok());

	Header tampered = header;
	tampered.timestamp += 1;
	EXPECT_FALSE(verifyHeader(tampered, keys[0].publicKey(), committee_size, quorum, 8).ok());

	Header bad_signature = header;
	bad_signature.signature[0] = static_cast<std::uint8_t>(bad_signature.signature[0] ^ 0xFFU);
	EXPECT_FALSE(verifyHeader(bad_signature, keys[0].publicKey(), committee_size, quorum, 8).ok());

	EXPECT_FALSE(verifyHeader(header, keys[1].publicKey(), committee_size, quorum, 8).ok());
}

TEST(PrimaryConsensusTest, HeaderValidationRules)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t committee_size = 4;
	constexpr std::size_t quorum = 3;

	{
		const Header round1_with_parent = makeSignedHeader(
			0,
			1,
			100,
			{makeHash(9)},
			{},
			keys);
		EXPECT_FALSE(validateHeader(round1_with_parent, committee_size, quorum, 8).ok());
	}
	{
		const Header too_few_parents = makeSignedHeader(
			0,
			2,
			100,
			{makeHash(1), makeHash(2)},
			{},
			keys);
		EXPECT_FALSE(validateHeader(too_few_parents, committee_size, quorum, 8).ok());
	}
	{
		const Header duplicate_parents = makeSignedHeader(
			0,
			2,
			100,
			{makeHash(1), makeHash(1), makeHash(2)},
			{},
			keys);
		EXPECT_FALSE(validateHeader(duplicate_parents, committee_size, quorum, 8).ok());
	}
	{
		const Header zero_parent = makeSignedHeader(
			0,
			2,
			100,
			{Hash{}, makeHash(2), makeHash(3)},
			{},
			keys);
		EXPECT_FALSE(validateHeader(zero_parent, committee_size, quorum, 8).ok());
	}
	{
		const Header duplicate_batches = makeSignedHeader(
			0,
			1,
			100,
			{},
			{makeDescriptor(1), makeDescriptor(1)},
			keys);
		EXPECT_FALSE(validateHeader(duplicate_batches, committee_size, quorum, 8).ok());
	}
	{
		const Header too_many_batches = makeSignedHeader(
			0,
			1,
			100,
			{},
			{makeDescriptor(1), makeDescriptor(2)},
			keys);
		EXPECT_FALSE(validateHeader(too_many_batches, committee_size, quorum, 1).ok());
	}
	{
		Header wrong_version = makeSignedHeader(0, 1, 100, {}, {}, keys);
		wrong_version.version = 2;
		EXPECT_FALSE(validateHeader(wrong_version, committee_size, quorum, 8).ok());
	}
	{
		const Header zero_round = makeSignedHeader(0, 0, 100, {}, {}, keys);
		EXPECT_FALSE(validateHeader(zero_round, committee_size, quorum, 8).ok());
	}
	{
		Header outside_committee{};
		outside_committee.version = kConsensusProtocolVersion;
		outside_committee.author = 7;
		outside_committee.round = 1;
		outside_committee.timestamp = 100;
		EXPECT_TRUE(signHeader(outside_committee, keys[0]).ok());
		EXPECT_FALSE(validateHeader(outside_committee, committee_size, quorum, 8).ok());
	}
}

TEST(PrimaryConsensusTest, VoteSignVerifyAndTamperDetection)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t committee_size = 4;
	const Header header = makeSignedHeader(0, 1, 100, {}, {makeDescriptor(1)}, keys);
	auto vote_result = createVote(header, 1, keys[1]);
	ASSERT_TRUE(vote_result.has_value());
	Vote vote = *vote_result;
	EXPECT_TRUE(verifyVote(vote, keys[1].publicKey(), committee_size).ok());

	Vote tampered = vote;
	tampered.round += 1;
	EXPECT_FALSE(verifyVote(tampered, keys[1].publicKey(), committee_size).ok());

	Vote wrong_key = vote;
	wrong_key.voter = 2;
	EXPECT_FALSE(verifyVote(wrong_key, keys[2].publicKey(), committee_size).ok());

	Vote zero_digest = vote;
	zero_digest.header_digest = Hash{};
	EXPECT_FALSE(verifyVote(zero_digest, keys[1].publicKey(), committee_size).ok());
}

TEST(PrimaryConsensusTest, CertificateValidationRules)
{
	const auto keys = makeKeys(4);
	const auto committee = makeCommittee(keys);
	constexpr std::size_t quorum = 3;
	const Header header = makeSignedHeader(0, 1, 100, {}, {makeDescriptor(1)}, keys);
	Certificate certificate = makeCertificate(header, keys, quorum);
	ASSERT_EQ(certificate.signatures.size(), quorum);
	EXPECT_TRUE(validateCertificate(certificate, committee, quorum, 8).ok());

	Certificate too_few = certificate;
	too_few.signatures.pop_back();
	const auto too_few_hash = finalizeCertificate(too_few);
	EXPECT_TRUE(too_few_hash.has_value());
	EXPECT_FALSE(validateCertificate(too_few, committee, quorum, 8).ok());

	Certificate duplicate_signer = certificate;
	duplicate_signer.signatures.push_back(duplicate_signer.signatures.front());
	const auto duplicate_hash = finalizeCertificate(duplicate_signer);
	EXPECT_TRUE(duplicate_hash.has_value());
	EXPECT_FALSE(validateCertificate(duplicate_signer, committee, quorum, 8).ok());

	Certificate bad_signature = certificate;
	bad_signature.signatures[0].signature[0] =
		static_cast<std::uint8_t>(bad_signature.signatures[0].signature[0] ^ 0xFFU);
	const auto bad_signature_hash = finalizeCertificate(bad_signature);
	EXPECT_TRUE(bad_signature_hash.has_value());
	EXPECT_FALSE(validateCertificate(bad_signature, committee, quorum, 8).ok());

	Certificate hash_mismatch = certificate;
	hash_mismatch.hash.bytes[0] = static_cast<std::uint8_t>(hash_mismatch.hash.bytes[0] ^ 0xFFU);
	EXPECT_FALSE(validateCertificate(hash_mismatch, committee, quorum, 8).ok());

	Certificate wrong_signer_set = certificate;
	wrong_signer_set.signatures[0].validator = 3;
	const auto wrong_signer_hash = finalizeCertificate(wrong_signer_set);
	EXPECT_TRUE(wrong_signer_hash.has_value());
	EXPECT_FALSE(validateCertificate(wrong_signer_set, committee, quorum, 8).ok());

	Certificate missing_author_key = certificate;
	missing_author_key.header.author = 9;
	EXPECT_FALSE(validateCertificate(missing_author_key, committee, quorum, 8).ok());
}

TEST(PrimaryConsensusTest, CodecRoundTrips)
{
	const auto keys = makeKeys(4);
	const Header header = makeSignedHeader(
		1,
		2,
		123456,
		{makeHash(1), makeHash(2), makeHash(3)},
		{makeDescriptor(5), makeDescriptor(6)},
		keys);
	const auto encoded_header = encodeHeader(header);
	ASSERT_TRUE(encoded_header.has_value());
	const auto decoded_header = decodeHeader(*encoded_header);
	ASSERT_TRUE(decoded_header.has_value());
	EXPECT_EQ(decoded_header->version, header.version);
	EXPECT_EQ(decoded_header->author, header.author);
	EXPECT_EQ(decoded_header->round, header.round);
	EXPECT_EQ(decoded_header->timestamp, header.timestamp);
	EXPECT_EQ(decoded_header->batches.size(), header.batches.size());
	EXPECT_EQ(decoded_header->parents, header.parents);
	EXPECT_EQ(decoded_header->digest, header.digest);
	EXPECT_EQ(decoded_header->signature, header.signature);

	const auto vote = createVote(header, 2, keys[2]);
	ASSERT_TRUE(vote.has_value());
	const auto encoded_vote = encodeVote(*vote);
	ASSERT_TRUE(encoded_vote.has_value());
	const auto decoded_vote = decodeVote(*encoded_vote);
	ASSERT_TRUE(decoded_vote.has_value());
	EXPECT_EQ(decoded_vote->version, vote->version);
	EXPECT_EQ(decoded_vote->voter, vote->voter);
	EXPECT_EQ(decoded_vote->header_author, vote->header_author);
	EXPECT_EQ(decoded_vote->round, vote->round);
	EXPECT_EQ(decoded_vote->header_digest, vote->header_digest);
	EXPECT_EQ(decoded_vote->signature, vote->signature);

	const Certificate certificate = makeCertificate(header, keys, 3);
	const auto encoded_certificate = encodeCertificate(certificate);
	ASSERT_TRUE(encoded_certificate.has_value());
	const auto decoded_certificate = decodeCertificate(*encoded_certificate);
	ASSERT_TRUE(decoded_certificate.has_value());
	EXPECT_EQ(decoded_certificate->header.digest, certificate.header.digest);
	EXPECT_EQ(decoded_certificate->hash, certificate.hash);
	ASSERT_EQ(decoded_certificate->signatures.size(), certificate.signatures.size());
	for (std::size_t i = 0; i < certificate.signatures.size(); ++i)
	{
		EXPECT_EQ(decoded_certificate->signatures[i].validator, certificate.signatures[i].validator);
		EXPECT_EQ(decoded_certificate->signatures[i].signature, certificate.signatures[i].signature);
	}

	const std::vector<std::byte> truncated(
		encoded_header->begin(),
		encoded_header->begin() + 3);
	EXPECT_FALSE(decodeHeader(truncated).has_value());
	EXPECT_FALSE(decodeVote(truncated).has_value());
	EXPECT_FALSE(decodeCertificate(truncated).has_value());
}

TEST(PrimaryDagTest, InsertionValidationAndLookups)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t quorum = 3;
	const Certificate r1_0 = makeDagCertificate(1, 0, {}, 100, keys, quorum);
	const Certificate r1_1 = makeDagCertificate(1, 1, {}, 100, keys, quorum);
	const Certificate r1_2 = makeDagCertificate(1, 2, {}, 100, keys, quorum);
	const Certificate r2_0 = makeDagCertificate(
		2,
		0,
		{r1_0.hash, r1_1.hash, r1_2.hash},
		101,
		keys,
		quorum);
	const Certificate r2_1 = makeDagCertificate(
		2,
		1,
		{r1_0.hash, r1_1.hash, r1_2.hash},
		101,
		keys,
		quorum);

	Dag dag;
	EXPECT_EQ(dag.insert(r2_0), DagInsertResult::missing_dependency);
	EXPECT_EQ(dag.insert(r1_0), DagInsertResult::added);
	EXPECT_EQ(dag.insert(r1_0), DagInsertResult::duplicate);
	EXPECT_EQ(dag.insert(r1_1), DagInsertResult::added);
	EXPECT_EQ(dag.insert(r1_2), DagInsertResult::added);

	const Certificate conflicting = makeDagCertificate(1, 0, {}, 200, keys, quorum);
	EXPECT_EQ(dag.insert(conflicting), DagInsertResult::conflicting_certificate);

	EXPECT_EQ(dag.insert(r2_0), DagInsertResult::added);
	EXPECT_EQ(dag.insert(r2_1), DagInsertResult::added);
	EXPECT_EQ(dag.roundCount(1), 3U);
	EXPECT_EQ(dag.roundCount(2), 2U);
	EXPECT_EQ(dag.maxRound(), 2U);
	EXPECT_EQ(dag.supportCount(r1_0.hash, 2), 2U);
	EXPECT_EQ(dag.supportCount(r2_0.hash, 2), 0U);
	EXPECT_TRUE(dag.contains(r2_1.hash));
	EXPECT_NE(dag.get(r2_1.hash), nullptr);
	EXPECT_EQ(dag.get(makeHash(99)), nullptr);

	const auto round1 = dag.certificatesInRound(1);
	ASSERT_EQ(round1.size(), 3U);
	EXPECT_EQ(round1[0], r1_0.hash);
	EXPECT_EQ(round1[1], r1_1.hash);
	EXPECT_EQ(round1[2], r1_2.hash);

	const Certificate r3_bad_parent = makeDagCertificate(
		3,
		0,
		{r1_0.hash, r1_1.hash, r1_2.hash},
		102,
		keys,
		quorum);
	EXPECT_EQ(dag.insert(r3_bad_parent), DagInsertResult::invalid_parent_round);

	const Certificate duplicate_parent = makeDagCertificate(
		2,
		2,
		{r1_0.hash, r1_0.hash, r1_1.hash},
		101,
		keys,
		quorum);
	EXPECT_EQ(dag.insert(duplicate_parent), DagInsertResult::duplicate_parent_author);
}

TEST(PrimaryDagTest, CausalClosureAndTrim)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t quorum = 3;
	const Certificate r1_0 = makeDagCertificate(1, 0, {}, 100, keys, quorum);
	const Certificate r1_1 = makeDagCertificate(1, 1, {}, 100, keys, quorum);
	const Certificate r1_2 = makeDagCertificate(1, 2, {}, 100, keys, quorum);
	const Certificate r2_0 = makeDagCertificate(
		2,
		0,
		{r1_0.hash, r1_1.hash, r1_2.hash},
		101,
		keys,
		quorum);
	const Certificate r3_0 = makeDagCertificate(
		3,
		0,
		{r2_0.hash, r1_0.hash, r1_1.hash},
		102,
		keys,
		quorum);

	Dag dag;
	ASSERT_EQ(dag.insert(r1_0), DagInsertResult::added);
	ASSERT_EQ(dag.insert(r1_1), DagInsertResult::added);
	ASSERT_EQ(dag.insert(r1_2), DagInsertResult::added);
	ASSERT_EQ(dag.insert(r2_0), DagInsertResult::added);
	// r3_0 references r2_0 plus round-1 certificates; insertion is allowed
	// structurally only if all parents are from round 2, so build a valid r3.
	const Certificate r2_1 = makeDagCertificate(
		2,
		1,
		{r1_0.hash, r1_1.hash, r1_2.hash},
		101,
		keys,
		quorum);
	ASSERT_EQ(dag.insert(r2_1), DagInsertResult::added);
	const Certificate r3_valid = makeDagCertificate(
		3,
		0,
		{r2_0.hash, r2_1.hash, r1_2.hash},
		102,
		keys,
		quorum);
	EXPECT_EQ(dag.insert(r3_valid), DagInsertResult::invalid_parent_round);

	const auto closure = dag.causalClosure(r2_0.hash);
	ASSERT_EQ(closure.size(), 4U);
	EXPECT_EQ(closure[0], r1_0.hash);
	EXPECT_EQ(closure[1], r1_1.hash);
	EXPECT_EQ(closure[2], r1_2.hash);
	EXPECT_EQ(closure[3], r2_0.hash);
	(void)r3_0;

	const std::size_t removed = dag.trimBeforeRound(2);
	EXPECT_EQ(removed, 3U);
	EXPECT_FALSE(dag.contains(r1_0.hash));
	EXPECT_FALSE(dag.contains(r1_1.hash));
	EXPECT_FALSE(dag.contains(r1_2.hash));
	EXPECT_TRUE(dag.contains(r2_0.hash));
	EXPECT_EQ(dag.roundCount(1), 0U);
	EXPECT_EQ(dag.roundCount(2), 2U);
}

TEST(PrimaryBullsharkTest, CommitOrderingDeterminismAndDuplicatePrevention)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t quorum = 3;

	std::vector<Certificate> round1;
	for (ValidatorId author = 0; author < 4; ++author)
	{
		round1.push_back(makeDagCertificate(1, author, {}, 100, keys, quorum));
	}
	std::vector<Hash> round1_parents{
		round1[0].hash,
		round1[1].hash,
		round1[2].hash};
	std::vector<Certificate> round2;
	for (ValidatorId author = 0; author < 4; ++author)
	{
		round2.push_back(
			makeDagCertificate(2, author, round1_parents, 101, keys, quorum));
	}
	// Round-2 leader is validator (2 / 2) % 4 = 1.
	const Certificate& leader = round2[1];
	std::vector<Hash> round2_parents{
		round2[0].hash,
		round2[1].hash,
		round2[2].hash};
	std::vector<Certificate> round3;
	for (ValidatorId author = 0; author < 3; ++author)
	{
		round3.push_back(
			makeDagCertificate(3, author, round2_parents, 102, keys, quorum));
	}

	auto build_dag = [&](bool reverse_within_round) {
		Dag dag;
		auto insert_round = [&](const std::vector<Certificate>& certs) {
			if (reverse_within_round)
			{
				for (auto it = certs.rbegin(); it != certs.rend(); ++it)
				{
					EXPECT_EQ(dag.insert(*it), DagInsertResult::added);
				}
			}
			else
			{
				for (const auto& cert : certs)
				{
					EXPECT_EQ(dag.insert(cert), DagInsertResult::added);
				}
			}
		};
		insert_round(round1);
		insert_round(round2);
		insert_round(round3);
		return dag;
	};

	Dag dag = build_dag(false);
	BullsharkOrderer orderer(4, 1);
	EXPECT_EQ(orderer.leaderForRound(2), 1U);
	EXPECT_EQ(orderer.leaderForRound(4), 2U);
	EXPECT_TRUE(BullsharkOrderer::isDecisionRound(2));
	EXPECT_FALSE(BullsharkOrderer::isDecisionRound(3));

	const auto commits = orderer.advance(dag);
	ASSERT_EQ(commits.size(), 1U);
	const auto& commit = commits.front();
	EXPECT_EQ(commit.round, 2U);
	EXPECT_EQ(commit.leader, 1U);
	EXPECT_EQ(commit.leader_certificate, leader.hash);
	const std::vector<Hash> expected_order{
		round1[0].hash,
		round1[1].hash,
		round1[2].hash,
		leader.hash};
	EXPECT_EQ(commit.ordered_certificates, expected_order);
	EXPECT_EQ(orderer.nextDecisionRound(), 4U);
	EXPECT_TRUE(orderer.isCommitted(leader.hash));
	EXPECT_TRUE(orderer.isCommitted(round1[0].hash));
	EXPECT_EQ(orderer.committedCount(), expected_order.size());

	const auto second_advance = orderer.advance(dag);
	EXPECT_TRUE(second_advance.empty());

	Dag reverse_dag = build_dag(true);
	BullsharkOrderer reverse_orderer(4, 1);
	const auto reverse_commits = reverse_orderer.advance(reverse_dag);
	ASSERT_EQ(reverse_commits.size(), 1U);
	EXPECT_EQ(
		reverse_commits.front().ordered_certificates,
		commit.ordered_certificates);
}

TEST(PrimaryBullsharkTest, SkipsLeaderRoundWithoutQuorumSupport)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t quorum = 3;
	std::vector<Certificate> round1;
	for (ValidatorId author = 0; author < 4; ++author)
	{
		round1.push_back(makeDagCertificate(1, author, {}, 100, keys, quorum));
	}
	const std::vector<Hash> round1_parents{
		round1[0].hash,
		round1[1].hash,
		round1[2].hash};
	// Round-2 leader is validator 1; omit author 1 so no leader exists.
	std::vector<Certificate> round2;
	for (const ValidatorId author : {0U, 2U, 3U})
	{
		round2.push_back(
			makeDagCertificate(2, author, round1_parents, 101, keys, quorum));
	}
	const std::vector<Hash> round2_parents{
		round2[0].hash,
		round2[1].hash,
		round2[2].hash};
	std::vector<Certificate> round3;
	for (ValidatorId author = 0; author < 3; ++author)
	{
		round3.push_back(
			makeDagCertificate(3, author, round2_parents, 102, keys, quorum));
	}
	const std::vector<Hash> round3_parents{
		round3[0].hash,
		round3[1].hash,
		round3[2].hash};
	std::vector<Certificate> round4;
	for (ValidatorId author = 0; author < 3; ++author)
	{
		round4.push_back(
			makeDagCertificate(4, author, round3_parents, 103, keys, quorum));
	}

	Dag dag;
	for (const auto& cert : round1)
	{
		ASSERT_EQ(dag.insert(cert), DagInsertResult::added);
	}
	for (const auto& cert : round2)
	{
		ASSERT_EQ(dag.insert(cert), DagInsertResult::added);
	}
	for (const auto& cert : round3)
	{
		ASSERT_EQ(dag.insert(cert), DagInsertResult::added);
	}
	for (const auto& cert : round4)
	{
		ASSERT_EQ(dag.insert(cert), DagInsertResult::added);
	}

	BullsharkOrderer orderer(4, 1);
	const auto commits = orderer.advance(dag);
	EXPECT_TRUE(commits.empty());
	EXPECT_EQ(orderer.nextDecisionRound(), 4U);
}

TEST(PrimaryBullsharkTest, MarkRecoveredMarksCertificatesCommitted)
{
	const auto keys = makeKeys(4);
	constexpr std::size_t quorum = 3;
	const Certificate r1_0 = makeDagCertificate(1, 0, {}, 100, keys, quorum);
	const Certificate r1_1 = makeDagCertificate(1, 1, {}, 100, keys, quorum);
	const Certificate r1_2 = makeDagCertificate(1, 2, {}, 100, keys, quorum);
	const Certificate r2_0 = makeDagCertificate(
		2,
		0,
		{r1_0.hash, r1_1.hash, r1_2.hash},
		101,
		keys,
		quorum);
	const Certificate r3_0 = makeDagCertificate(
		3,
		0,
		{r2_0.hash, r1_0.hash, r1_1.hash},
		102,
		keys,
		quorum);

	Dag dag;
	ASSERT_EQ(dag.insert(r1_0), DagInsertResult::added);
	ASSERT_EQ(dag.insert(r1_1), DagInsertResult::added);
	ASSERT_EQ(dag.insert(r1_2), DagInsertResult::added);
	ASSERT_EQ(dag.insert(r2_0), DagInsertResult::added);
	(void)r3_0;

	BullsharkOrderer orderer(4, 1);
	orderer.markRecovered(dag);
	EXPECT_TRUE(orderer.isCommitted(r1_0.hash));
	EXPECT_TRUE(orderer.isCommitted(r2_0.hash));
	EXPECT_EQ(orderer.committedCount(), dag.size());
	EXPECT_EQ(orderer.nextDecisionRound(), 4U);
}

TEST(PrimaryFramingTest, HelloHeaderVoteAndCertificateFrames)
{
	const auto keys = makeKeys(2);
	const Header header = makeSignedHeader(0, 1, 100, {}, {makeDescriptor(1)}, keys);
	const auto encoded_header = encodeHeader(header);
	ASSERT_TRUE(encoded_header.has_value());
	const auto vote = createVote(header, 1, keys[1]);
	ASSERT_TRUE(vote.has_value());
	const auto encoded_vote = encodeVote(*vote);
	ASSERT_TRUE(encoded_vote.has_value());
	const Certificate certificate = makeCertificate(header, keys, 1);
	const auto encoded_certificate = encodeCertificate(certificate);
	ASSERT_TRUE(encoded_certificate.has_value());

	const auto hello_frame = encodePrimaryHelloFrame(42);
	ASSERT_EQ(hello_frame.size(), 10U);
	const std::span<const std::byte> hello_payload(hello_frame.data() + 4, hello_frame.size() - 4);
	ASSERT_TRUE(primaryMessageType(hello_payload).has_value());
	EXPECT_EQ(*primaryMessageType(hello_payload), PrimaryMessageType::hello);
	const auto hello_id = decodePrimaryHello(hello_payload);
	ASSERT_TRUE(hello_id.has_value());
	EXPECT_EQ(*hello_id, 42U);
	EXPECT_FALSE(primaryPayloadBody(hello_payload, PrimaryMessageType::header).has_value());

	const auto header_frame = encodePrimaryHeaderFrame(*encoded_header);
	const std::span<const std::byte> header_payload(
		header_frame.data() + 4,
		header_frame.size() - 4);
	EXPECT_EQ(*primaryMessageType(header_payload), PrimaryMessageType::header);
	const auto header_body = primaryPayloadBody(header_payload, PrimaryMessageType::header);
	ASSERT_TRUE(header_body.has_value());
	EXPECT_EQ(header_body->size(), encoded_header->size());

	const auto vote_frame = encodePrimaryVoteFrame(*encoded_vote);
	const std::span<const std::byte> vote_payload(vote_frame.data() + 4, vote_frame.size() - 4);
	EXPECT_EQ(*primaryMessageType(vote_payload), PrimaryMessageType::vote);
	const auto vote_body = primaryPayloadBody(vote_payload, PrimaryMessageType::vote);
	ASSERT_TRUE(vote_body.has_value());
	EXPECT_EQ(vote_body->size(), encoded_vote->size());

	const auto cert_frame = encodePrimaryCertificateFrame(*encoded_certificate);
	const std::span<const std::byte> cert_payload(cert_frame.data() + 4, cert_frame.size() - 4);
	EXPECT_EQ(*primaryMessageType(cert_payload), PrimaryMessageType::certificate);
	const auto cert_body = primaryPayloadBody(cert_payload, PrimaryMessageType::certificate);
	ASSERT_TRUE(cert_body.has_value());
	EXPECT_EQ(cert_body->size(), encoded_certificate->size());

	const std::span<const std::byte> empty;
	EXPECT_FALSE(primaryMessageType(empty).has_value());
	const std::byte invalid_type{static_cast<std::byte>(99)};
	EXPECT_FALSE(primaryMessageType(std::span<const std::byte>(&invalid_type, 1)).has_value());
}

TEST(PrimaryFramingTest, IncrementalFrameDecoderRoundTrip)
{
	const auto frame = encodePrimaryHelloFrame(7);
	FrameDecoder decoder(1024, 4096);
	EXPECT_TRUE(decoder.append(std::span<const std::byte>(frame.data(), 3)).ok());
	auto peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	EXPECT_FALSE(peeked->has_value());
	EXPECT_TRUE(
		decoder.append(std::span<const std::byte>(frame.data() + 3, frame.size() - 3)).ok());
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	const auto id = decodePrimaryHello(**peeked);
	ASSERT_TRUE(id.has_value());
	EXPECT_EQ(*id, 7U);
	decoder.consume();
	EXPECT_EQ(decoder.buffered(), 0U);
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	EXPECT_FALSE(peeked->has_value());
}

} // namespace
} // namespace catena::validator
