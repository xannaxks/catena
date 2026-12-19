#include "validator/core/crypto.hpp"

#include <array>
#include <cstdio>
#include <fstream>
#include <memory>
#include <vector>

#include <openssl/evp.h>
#include <openssl/rand.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace catena::validator {

namespace {

struct PkeyDeleter {
	void operator()(EVP_PKEY* key) const noexcept { EVP_PKEY_free(key); }
};

struct MdCtxDeleter {
	void operator()(EVP_MD_CTX* ctx) const noexcept { EVP_MD_CTX_free(ctx); }
};

using PkeyPtr = std::unique_ptr<EVP_PKEY, PkeyDeleter>;
using MdCtxPtr = std::unique_ptr<EVP_MD_CTX, MdCtxDeleter>;

} // namespace

std::string toHex(std::span<const std::uint8_t> data)
{
	static constexpr char kHexDigits[] = "0123456789abcdef";
	std::string result;
	result.resize(data.size() * 2);
	for (std::size_t i = 0; i < data.size(); ++i)
	{
		const auto byte = data[i];
		result[2 * i] = kHexDigits[byte >> 4U];
		result[2 * i + 1] = kHexDigits[byte & 0x0FU];
	}
	return result;
}

Result<Hash> sha256(std::span<const std::byte> data)
{
	Hash hash{};
	unsigned int length = 0;
	if (EVP_Digest(
			data.data(),
			data.size(),
			hash.bytes.data(),
			&length,
			EVP_sha256(),
			nullptr) != 1
		|| length != kHashSize)
	{
		return makeError(ErrorCode::io_error, "SHA-256 digest failed");
	}
	return hash;
}

Result<Hash> sha256(std::span<const std::uint8_t> data)
{
	return sha256(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(data.data()),
		data.size()));
}

Result<Hash> sha256(std::string_view data)
{
	return sha256(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(data.data()),
		data.size()));
}

SigningKey::SigningKey(std::array<std::uint8_t, 32> seed, PublicKey public_key)
	: seed_(seed), public_key_(public_key)
{
}

Result<SigningKey> SigningKey::fromSeed(std::span<const std::uint8_t, 32> seed)
{
	PkeyPtr pkey(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed.data(), seed.size()));
	if (!pkey)
	{
		return makeError(ErrorCode::invalid_argument, "invalid Ed25519 seed");
	}

	PublicKey public_key{};
	std::size_t public_key_length = public_key.bytes.size();
	if (EVP_PKEY_get_raw_public_key(pkey.get(), public_key.bytes.data(), &public_key_length) != 1
		|| public_key_length != public_key.bytes.size())
	{
		return makeError(ErrorCode::invalid_argument, "failed to derive Ed25519 public key");
	}

	std::array<std::uint8_t, 32> seed_copy{};
	for (std::size_t i = 0; i < seed_copy.size(); ++i)
	{
		seed_copy[i] = seed[i];
	}
	return SigningKey{seed_copy, public_key};
}

Result<SigningKey> SigningKey::generate()
{
	std::array<std::uint8_t, 32> seed{};
	if (RAND_bytes(seed.data(), static_cast<int>(seed.size())) != 1)
	{
		return makeError(ErrorCode::io_error, "failed to generate random seed");
	}
	return fromSeed(seed);
}

Result<SigningKey> SigningKey::loadFromFile(const std::string& path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file)
	{
		return makeError(ErrorCode::not_found, "unable to open key file: " + path);
	}
	const auto size = file.tellg();
	if (size != static_cast<std::streamoff>(32))
	{
		return makeError(ErrorCode::corruption, "key file must contain exactly 32 bytes");
	}
	file.seekg(0, std::ios::beg);
	std::array<std::uint8_t, 32> seed{};
	if (!file.read(reinterpret_cast<char*>(seed.data()), static_cast<std::streamsize>(seed.size())))
	{
		return makeError(ErrorCode::io_error, "failed to read key file: " + path);
	}
	return fromSeed(seed);
}

Status SigningKey::saveToFile(const std::string& path) const
{
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if (!file)
	{
		return Status::error(ErrorCode::io_error, "unable to open key file for writing: " + path);
	}
	file.write(reinterpret_cast<const char*>(seed_.data()), static_cast<std::streamsize>(seed_.size()));
	file.flush();
	if (!file)
	{
		return Status::error(ErrorCode::io_error, "failed to write key file: " + path);
	}
#ifndef _WIN32
	if (::chmod(path.c_str(), S_IRUSR | S_IWUSR) != 0)
	{
		return Status::error(ErrorCode::io_error, "failed to restrict key file permissions");
	}
#endif
	return Status::success();
}

Result<Signature> SigningKey::sign(std::span<const std::byte> message) const
{
	PkeyPtr pkey(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed_.data(), seed_.size()));
	if (!pkey)
	{
		return makeError(ErrorCode::invalid_state, "failed to load Ed25519 signing key");
	}

	MdCtxPtr ctx(EVP_MD_CTX_new());
	if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) != 1)
	{
		return makeError(ErrorCode::io_error, "failed to initialize Ed25519 signing");
	}

	Signature signature{};
	std::size_t signature_length = signature.size();
	const auto* data = message.empty()
		? reinterpret_cast<const unsigned char*>("")
		: reinterpret_cast<const unsigned char*>(message.data());
	if (EVP_DigestSign(ctx.get(), signature.data(), &signature_length, data, message.size()) != 1
		|| signature_length != signature.size())
	{
		return makeError(ErrorCode::io_error, "Ed25519 signing failed");
	}
	return signature;
}

Status verifySignature(
	const PublicKey& public_key,
	std::span<const std::byte> message,
	const Signature& signature)
{
	PkeyPtr pkey(EVP_PKEY_new_raw_public_key(
		EVP_PKEY_ED25519, nullptr, public_key.bytes.data(), public_key.bytes.size()));
	if (!pkey)
	{
		return Status::error(ErrorCode::invalid_argument, "invalid Ed25519 public key");
	}

	MdCtxPtr ctx(EVP_MD_CTX_new());
	if (!ctx || EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) != 1)
	{
		return Status::error(ErrorCode::io_error, "failed to initialize Ed25519 verification");
	}

	const auto* data = message.empty()
		? reinterpret_cast<const unsigned char*>("")
		: reinterpret_cast<const unsigned char*>(message.data());
	if (EVP_DigestVerify(ctx.get(), signature.data(), signature.size(), data, message.size()) != 1)
	{
		return Status::error(ErrorCode::invalid_argument, "signature verification failed");
	}
	return Status::success();
}

} // namespace catena::validator
