#include "validator/primary/consensus.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <unordered_set>

#include "validator/core/crypto.hpp"
#include "validator/storage/serialization/codec.hpp"

namespace catena::validator {

namespace {

constexpr std::size_t kMaxHeaderBatchesWire = 1U << 20U;
constexpr std::size_t kMaxHeaderParentsWire = 1U << 16U;
constexpr std::size_t kMaxCertificateSignaturesWire = 1U << 16U;

void writeHeaderFields(BinaryWriter& writer, const Header& header)
{
	writer.writeU8(header.version);
	writer.writeU32(header.author);
	writer.writeU64(header.round);
	writer.writeU64(header.timestamp);
	writer.writeU32(static_cast<std::uint32_t>(header.batches.size()));
	for (const auto& batch : header.batches)
	{
		encodeBatchDescriptor(writer, batch);
	}
	writer.writeU32(static_cast<std::uint32_t>(header.parents.size()));
	for (const auto& parent : header.parents)
	{
		writer.writeHash(parent);
	}
}

Result<Header> readHeaderFields(BinaryReader& reader)
{
	Header header{};
	const auto version = reader.readU8();
	if (!version)
	{
		return std::unexpected(version.error());
	}
	header.version = *version;
	const auto author = reader.readU32();
	if (!author)
	{
		return std::unexpected(author.error());
	}
	header.author = *author;
	const auto round = reader.readU64();
	if (!round)
	{
		return std::unexpected(round.error());
	}
	header.round = *round;
	const auto timestamp = reader.readU64();
	if (!timestamp)
	{
		return std::unexpected(timestamp.error());
	}
	header.timestamp = *timestamp;

	const auto batch_count = reader.readU32();
	if (!batch_count)
	{
		return std::unexpected(batch_count.error());
	}
	if (*batch_count > kMaxHeaderBatchesWire)
	{
		return makeError(ErrorCode::corruption, "header batch count exceeds limit");
	}
	header.batches.reserve(*batch_count);
	for (std::uint32_t i = 0; i < *batch_count; ++i)
	{
		const auto descriptor = decodeBatchDescriptor(reader);
		if (!descriptor)
		{
			return std::unexpected(descriptor.error());
		}
		header.batches.push_back(*descriptor);
	}

	const auto parent_count = reader.readU32();
	if (!parent_count)
	{
		return std::unexpected(parent_count.error());
	}
	if (*parent_count > kMaxHeaderParentsWire)
	{
		return makeError(ErrorCode::corruption, "header parent count exceeds limit");
	}
	header.parents.reserve(*parent_count);
	for (std::uint32_t i = 0; i < *parent_count; ++i)
	{
		const auto parent = reader.readHash();
		if (!parent)
		{
			return std::unexpected(parent.error());
		}
		header.parents.push_back(*parent);
	}
	return header;
}

Result<Hash> computeVoteDigest(const Vote& vote)
{
	BinaryWriter writer;
	writer.writeU8(vote.version);
	writer.writeU32(vote.voter);
	writer.writeU32(vote.header_author);
	writer.writeU64(vote.round);
	writer.writeHash(vote.header_digest);
	const auto& bytes = writer.data();
	return sha256(bytes);
}

} // namespace

Result<std::vector<std::byte>> encodeHeaderCanonical(const Header& header)
{
	BinaryWriter writer;
	writeHeaderFields(writer, header);
	return writer.take();
}

Result<Hash> computeHeaderDigest(const Header& header)
{
	const auto canonical = encodeHeaderCanonical(header);
	if (!canonical)
	{
		return std::unexpected(canonical.error());
	}
	return sha256(*canonical);
}

Status signHeader(Header& header, const SigningKey& key)
{
	const auto digest = computeHeaderDigest(header);
	if (!digest)
	{
		return digest.error();
	}
	header.digest = *digest;
	const auto signature = key.sign(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(header.digest.bytes.data()),
		header.digest.bytes.size()));
	if (!signature)
	{
		return signature.error();
	}
	header.signature = *signature;
	return Status::success();
}

Status validateHeader(
	const Header& header,
	std::size_t committee_size,
	std::size_t quorum,
	std::size_t max_batches)
{
	if (header.version != kConsensusProtocolVersion)
	{
		return Status::error(ErrorCode::protocol_error, "unsupported header version");
	}
	if (header.author >= committee_size)
	{
		return Status::error(ErrorCode::protocol_error, "header author is outside committee");
	}
	if (header.round == 0)
	{
		return Status::error(ErrorCode::protocol_error, "header round must be positive");
	}
	if (header.batches.size() > max_batches)
	{
		return Status::error(ErrorCode::protocol_error, "header exceeds batch limit");
	}
	if (header.round == 1)
	{
		if (!header.parents.empty())
		{
			return Status::error(ErrorCode::protocol_error, "round-one header must not have parents");
		}
	}
	else
	{
		if (header.parents.size() < quorum || header.parents.size() > committee_size)
		{
			return Status::error(ErrorCode::protocol_error, "header parent count is outside quorum bounds");
		}
	}

	std::set<Hash> unique_parents;
	for (const auto& parent : header.parents)
	{
		if (parent.isZero())
		{
			return Status::error(ErrorCode::protocol_error, "header parent hash is zero");
		}
		if (!unique_parents.insert(parent).second)
		{
			return Status::error(ErrorCode::protocol_error, "header contains duplicate parent");
		}
	}

	std::unordered_set<Hash, HashHash> unique_batches;
	for (const auto& batch : header.batches)
	{
		if (batch.id == kInvalidBatchId || batch.hash.isZero())
		{
			return Status::error(ErrorCode::protocol_error, "header contains unset batch reference");
		}
		if (!unique_batches.insert(batch.hash).second)
		{
			return Status::error(ErrorCode::protocol_error, "header contains duplicate batch reference");
		}
	}

	const auto digest = computeHeaderDigest(header);
	if (!digest)
	{
		return digest.error();
	}
	if (!(*digest == header.digest))
	{
		return Status::error(ErrorCode::corruption, "header digest mismatch");
	}
	return Status::success();
}

Status verifyHeader(
	const Header& header,
	const PublicKey& author_key,
	std::size_t committee_size,
	std::size_t quorum,
	std::size_t max_batches)
{
	const auto structure = validateHeader(header, committee_size, quorum, max_batches);
	if (!structure)
	{
		return structure;
	}
	return verifySignature(
		author_key,
		std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(header.digest.bytes.data()),
			header.digest.bytes.size()),
		header.signature);
}

Result<Vote> createVote(
	const Header& header,
	ValidatorId voter_id,
	const SigningKey& key)
{
	Vote vote{};
	vote.version = kConsensusProtocolVersion;
	vote.voter = voter_id;
	vote.header_author = header.author;
	vote.round = header.round;
	vote.header_digest = header.digest;
	const auto digest = computeVoteDigest(vote);
	if (!digest)
	{
		return std::unexpected(digest.error());
	}
	const auto signature = key.sign(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(digest->bytes.data()),
		digest->bytes.size()));
	if (!signature)
	{
		return std::unexpected(signature.error());
	}
	vote.signature = *signature;
	return vote;
}

Status verifyVote(
	const Vote& vote,
	const PublicKey& voter_key,
	std::size_t committee_size)
{
	if (vote.version != kConsensusProtocolVersion)
	{
		return Status::error(ErrorCode::protocol_error, "unsupported vote version");
	}
	if (vote.voter >= committee_size || vote.header_author >= committee_size)
	{
		return Status::error(ErrorCode::protocol_error, "vote validator id outside committee");
	}
	if (vote.round == 0 || vote.header_digest.isZero())
	{
		return Status::error(ErrorCode::protocol_error, "vote references invalid header");
	}
	const auto digest = computeVoteDigest(vote);
	if (!digest)
	{
		return digest.error();
	}
	return verifySignature(
		voter_key,
		std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(digest->bytes.data()),
			digest->bytes.size()),
		vote.signature);
}

Result<Hash> computeCertificateHash(const Certificate& certificate)
{
	BinaryWriter writer;
	writer.writeHash(certificate.header.digest);
	std::vector<SignatureEntry> sorted = certificate.signatures;
	std::sort(
		sorted.begin(),
		sorted.end(),
		[](const SignatureEntry& lhs, const SignatureEntry& rhs) {
			return lhs.validator < rhs.validator;
		});
	writer.writeU32(static_cast<std::uint32_t>(sorted.size()));
	for (const auto& entry : sorted)
	{
		writer.writeU32(entry.validator);
		writer.writeSignature(entry.signature);
	}
	return sha256(writer.data());
}

Result<Hash> finalizeCertificate(Certificate& certificate)
{
	std::sort(
		certificate.signatures.begin(),
		certificate.signatures.end(),
		[](const SignatureEntry& lhs, const SignatureEntry& rhs) {
			return lhs.validator < rhs.validator;
		});
	const auto hash = computeCertificateHash(certificate);
	if (!hash)
	{
		return std::unexpected(hash.error());
	}
	certificate.hash = *hash;
	return *hash;
}

Status validateCertificate(
	const Certificate& certificate,
	const std::map<ValidatorId, PublicKey>& committee_keys,
	std::size_t quorum,
	std::size_t max_batches)
{
	const auto& header = certificate.header;
	const auto author_key = committee_keys.find(header.author);
	if (author_key == committee_keys.end())
	{
		return Status::error(ErrorCode::protocol_error, "certificate author key is unknown");
	}
	const auto header_status = verifyHeader(
		header,
		author_key->second,
		committee_keys.size(),
		quorum,
		max_batches);
	if (!header_status)
	{
		return header_status;
	}
	if (certificate.signatures.size() < quorum || certificate.signatures.size() > committee_keys.size())
	{
		return Status::error(ErrorCode::protocol_error, "certificate signature count outside quorum bounds");
	}
	std::set<ValidatorId> seen;
	for (const auto& entry : certificate.signatures)
	{
		if (!seen.insert(entry.validator).second)
		{
			return Status::error(ErrorCode::protocol_error, "certificate has duplicate signer");
		}
		const auto voter_key = committee_keys.find(entry.validator);
		if (voter_key == committee_keys.end())
		{
			return Status::error(ErrorCode::protocol_error, "certificate signer key is unknown");
		}
		Vote vote{};
		vote.version = kConsensusProtocolVersion;
		vote.voter = entry.validator;
		vote.header_author = header.author;
		vote.round = header.round;
		vote.header_digest = header.digest;
		const auto vote_digest = computeVoteDigest(vote);
		if (!vote_digest)
		{
			return vote_digest.error();
		}
		const auto verified = verifySignature(
			voter_key->second,
			std::span<const std::byte>(
				reinterpret_cast<const std::byte*>(vote_digest->bytes.data()),
				vote_digest->bytes.size()),
			entry.signature);
		if (!verified)
		{
			return verified;
		}
	}
	const auto expected_hash = computeCertificateHash(certificate);
	if (!expected_hash)
	{
		return expected_hash.error();
	}
	if (!(*expected_hash == certificate.hash))
	{
		return Status::error(ErrorCode::corruption, "certificate hash mismatch");
	}
	return Status::success();
}

Result<std::vector<std::byte>> encodeHeader(const Header& header)
{
	BinaryWriter writer;
	writeHeaderFields(writer, header);
	writer.writeHash(header.digest);
	writer.writeSignature(header.signature);
	return writer.take();
}

Result<Header> decodeHeader(std::span<const std::byte> bytes)
{
	BinaryReader reader(bytes);
	auto header = readHeaderFields(reader);
	if (!header)
	{
		return std::unexpected(header.error());
	}
	const auto digest = reader.readHash();
	if (!digest)
	{
		return std::unexpected(digest.error());
	}
	header->digest = *digest;
	const auto signature = reader.readSignature();
	if (!signature)
	{
		return std::unexpected(signature.error());
	}
	header->signature = *signature;
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after header");
	}
	return *header;
}

Result<std::vector<std::byte>> encodeVote(const Vote& vote)
{
	BinaryWriter writer;
	writer.writeU8(vote.version);
	writer.writeU32(vote.voter);
	writer.writeU32(vote.header_author);
	writer.writeU64(vote.round);
	writer.writeHash(vote.header_digest);
	writer.writeSignature(vote.signature);
	return writer.take();
}

Result<Vote> decodeVote(std::span<const std::byte> bytes)
{
	BinaryReader reader(bytes);
	Vote vote{};
	const auto version = reader.readU8();
	if (!version)
	{
		return std::unexpected(version.error());
	}
	vote.version = *version;
	const auto voter = reader.readU32();
	if (!voter)
	{
		return std::unexpected(voter.error());
	}
	vote.voter = *voter;
	const auto author = reader.readU32();
	if (!author)
	{
		return std::unexpected(author.error());
	}
	vote.header_author = *author;
	const auto round = reader.readU64();
	if (!round)
	{
		return std::unexpected(round.error());
	}
	vote.round = *round;
	const auto digest = reader.readHash();
	if (!digest)
	{
		return std::unexpected(digest.error());
	}
	vote.header_digest = *digest;
	const auto signature = reader.readSignature();
	if (!signature)
	{
		return std::unexpected(signature.error());
	}
	vote.signature = *signature;
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after vote");
	}
	return vote;
}

Result<std::vector<std::byte>> encodeCertificate(const Certificate& certificate)
{
	const auto encoded_header = encodeHeader(certificate.header);
	if (!encoded_header)
	{
		return std::unexpected(encoded_header.error());
	}
	BinaryWriter writer;
	writer.writeU8(kConsensusProtocolVersion);
	writer.writeBytes(*encoded_header);
	writer.writeU32(static_cast<std::uint32_t>(certificate.signatures.size()));
	for (const auto& entry : certificate.signatures)
	{
		writer.writeU32(entry.validator);
		writer.writeSignature(entry.signature);
	}
	writer.writeHash(certificate.hash);
	return writer.take();
}

Result<Certificate> decodeCertificate(std::span<const std::byte> bytes)
{
	BinaryReader reader(bytes);
	const auto version = reader.readU8();
	if (!version)
	{
		return std::unexpected(version.error());
	}
	if (*version != kConsensusProtocolVersion)
	{
		return makeError(ErrorCode::corruption, "unsupported certificate encoding version");
	}

	// Header is length-delimited implicitly by its own fields; decode it from
	// the remaining stream by re-encoding after reading the fixed structure.
	// To keep decoding simple and unambiguous, read header fields directly.
	auto header = readHeaderFields(reader);
	if (!header)
	{
		return std::unexpected(header.error());
	}
	const auto header_digest = reader.readHash();
	if (!header_digest)
	{
		return std::unexpected(header_digest.error());
	}
	header->digest = *header_digest;
	const auto header_signature = reader.readSignature();
	if (!header_signature)
	{
		return std::unexpected(header_signature.error());
	}
	header->signature = *header_signature;

	const auto count = reader.readU32();
	if (!count)
	{
		return std::unexpected(count.error());
	}
	if (*count > kMaxCertificateSignaturesWire)
	{
		return makeError(ErrorCode::corruption, "certificate signature count exceeds limit");
	}
	Certificate certificate{};
	certificate.header = *header;
	certificate.signatures.reserve(*count);
	for (std::uint32_t i = 0; i < *count; ++i)
	{
		const auto validator = reader.readU32();
		if (!validator)
		{
			return std::unexpected(validator.error());
		}
		const auto signature = reader.readSignature();
		if (!signature)
		{
			return std::unexpected(signature.error());
		}
		SignatureEntry entry{};
		entry.validator = *validator;
		entry.signature = *signature;
		certificate.signatures.push_back(entry);
	}
	const auto hash = reader.readHash();
	if (!hash)
	{
		return std::unexpected(hash.error());
	}
	certificate.hash = *hash;
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after certificate");
	}
	return certificate;
}

} // namespace catena::validator
