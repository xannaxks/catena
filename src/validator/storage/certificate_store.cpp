#include "validator/storage/certificate_store.hpp"

#include "validator/storage/serialization/codec.hpp"

namespace catena::validator {

namespace {

std::span<const std::byte> asBytes(std::string_view value)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size());
}

} // namespace

CertificateStore::CertificateStore(Database& database, bool sync_writes)
	: database_(database), sync_writes_(sync_writes)
{
}

Status CertificateStore::put(const Hash& hash, std::span<const std::byte> serialized)
{
	const auto key = certificateKey(hash);
	return database_.put(
		ColumnFamilyId::certificates,
		asBytes(std::string_view{key}),
		serialized,
		sync_writes_);
}

Result<std::vector<std::byte>> CertificateStore::get(const Hash& hash) const
{
	const auto key = certificateKey(hash);
	return database_.get(
		ColumnFamilyId::certificates,
		asBytes(std::string_view{key}));
}

Result<bool> CertificateStore::exists(const Hash& hash) const
{
	const auto key = certificateKey(hash);
	return database_.exists(
		ColumnFamilyId::certificates,
		asBytes(std::string_view{key}));
}

Status CertificateStore::erase(const Hash& hash)
{
	const auto key = certificateKey(hash);
	return database_.erase(
		ColumnFamilyId::certificates,
		asBytes(std::string_view{key}),
		sync_writes_);
}

} // namespace catena::validator
