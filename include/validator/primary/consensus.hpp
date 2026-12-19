/*
 * @file consensus.hpp
 * @brief Consensus header, vote, and certificate types and codecs.
 *
 * Catena v1 consensus profile (documented in docs/consensus.md) follows the
 * round-based DAG model of Narwhal/Bullshark (arXiv:2109.06133 and
 * arXiv:2201.05677): signed headers reference quorum parents from the previous
 * round, validators vote on valid headers, and a certificate is a header with a
 * quorum of distinct validator signatures. This is an initial profile and is
 * not wire-compatible with any external Narwhal/Bullshark implementation.
 */

#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <vector>

#include "validator/core/crypto.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Consensus protocol version for Catena v1 profile.
inline constexpr std::uint8_t kConsensusProtocolVersion = 1;

/// @brief A validator's proposal for one DAG round.
struct Header {
	std::uint8_t version{kConsensusProtocolVersion};
	ValidatorId author{kInvalidValidatorId};
	std::uint64_t round{0};
	std::uint64_t timestamp{0};
	std::vector<BatchDescriptor> batches;
	std::vector<Hash> parents;
	Hash digest{};
	Signature signature{};
};

/// @brief A validator's signature approving a header.
struct Vote {
	std::uint8_t version{kConsensusProtocolVersion};
	ValidatorId voter{kInvalidValidatorId};
	ValidatorId header_author{kInvalidValidatorId};
	std::uint64_t round{0};
	Hash header_digest{};
	Signature signature{};
};

/// @brief One validator signature included in a certificate.
struct SignatureEntry {
	ValidatorId validator{kInvalidValidatorId};
	Signature signature{};
};

/// @brief A header endorsed by a quorum of validators.
struct Certificate {
	Header header{};
	std::vector<SignatureEntry> signatures;
	Hash hash{};
};

/// @brief Encodes the canonical header bytes covered by the header digest.
[[nodiscard]] Result<std::vector<std::byte>> encodeHeaderCanonical(const Header& header);

/// @brief Computes the header digest over its canonical fields.
[[nodiscard]] Result<Hash> computeHeaderDigest(const Header& header);

/// @brief Signs a header digest and populates its digest and signature fields.
[[nodiscard]] Status signHeader(Header& header, const SigningKey& key);

/// @brief Validates header structure, digest, and author signature.
[[nodiscard]] Status validateHeader(
	const Header& header,
	std::size_t committee_size,
	std::size_t quorum,
	std::size_t max_batches);

/// @brief Validates the header digest and signature against @p author_key.
[[nodiscard]] Status verifyHeader(
	const Header& header,
	const PublicKey& author_key,
	std::size_t committee_size,
	std::size_t quorum,
	std::size_t max_batches);

/// @brief Creates a signed vote for @p header by @p voter_id.
[[nodiscard]] Result<Vote> createVote(
	const Header& header,
	ValidatorId voter_id,
	const SigningKey& key);

/// @brief Validates a vote's fields and signature against @p voter_key.
[[nodiscard]] Status verifyVote(
	const Vote& vote,
	const PublicKey& voter_key,
	std::size_t committee_size);

/// @brief Sorts signature entries by validator id and computes the certificate hash.
[[nodiscard]] Result<Hash> finalizeCertificate(Certificate& certificate);

/// @brief Computes the deterministic certificate hash over header digest and signatures.
[[nodiscard]] Result<Hash> computeCertificateHash(const Certificate& certificate);

/// @brief Validates a certificate against the committee public keys and quorum.
[[nodiscard]] Status validateCertificate(
	const Certificate& certificate,
	const std::map<ValidatorId, PublicKey>& committee_keys,
	std::size_t quorum,
	std::size_t max_batches);

/// @brief Serializes a header for network transmission.
[[nodiscard]] Result<std::vector<std::byte>> encodeHeader(const Header& header);

/// @brief Deserializes a header.
[[nodiscard]] Result<Header> decodeHeader(std::span<const std::byte> bytes);

/// @brief Serializes a vote for network transmission.
[[nodiscard]] Result<std::vector<std::byte>> encodeVote(const Vote& vote);

/// @brief Deserializes a vote.
[[nodiscard]] Result<Vote> decodeVote(std::span<const std::byte> bytes);

/// @brief Serializes a certificate for network transmission and storage.
[[nodiscard]] Result<std::vector<std::byte>> encodeCertificate(const Certificate& certificate);

/// @brief Deserializes a certificate.
[[nodiscard]] Result<Certificate> decodeCertificate(std::span<const std::byte> bytes);

} // namespace catena::validator
