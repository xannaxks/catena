#include "validator/storage/database.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/slice.h>

namespace catena::validator {

namespace {

constexpr std::array<const char*, static_cast<std::size_t>(ColumnFamilyId::count) + 1> kColumnFamilyNames{
	"default",
	"batches",
	"blocks",
	"accounts",
	"metadata",
	"certificates",
};

const char* columnFamilyName(ColumnFamilyId id)
{
	const auto index = static_cast<std::size_t>(id);
	if (index >= static_cast<std::size_t>(ColumnFamilyId::count))
	{
		return nullptr;
	}
	return kColumnFamilyNames[index + 1];
}

ErrorCode mapRocksError(const rocksdb::Status& status)
{
	if (status.IsNotFound())
	{
		return ErrorCode::not_found;
	}
	if (status.IsCorruption())
	{
		return ErrorCode::corruption;
	}
	if (status.IsInvalidArgument())
	{
		return ErrorCode::invalid_argument;
	}
	if (status.IsIOError())
	{
		return ErrorCode::io_error;
	}
	return ErrorCode::persistence_failed;
}

Status mapRocksStatus(const rocksdb::Status& status)
{
	if (status.ok())
	{
		return Status::success();
	}
	return Status::error(mapRocksError(status), status.ToString());
}

rocksdb::Slice toSlice(std::span<const std::byte> bytes)
{
	return rocksdb::Slice(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

rocksdb::Slice toSlice(std::string_view bytes)
{
	return rocksdb::Slice(bytes.data(), bytes.size());
}

} // namespace

struct Database::Impl {
	std::unique_ptr<rocksdb::DB> db;
	std::unique_ptr<rocksdb::ColumnFamilyHandle> default_cf;
	std::array<std::unique_ptr<rocksdb::ColumnFamilyHandle>, static_cast<std::size_t>(ColumnFamilyId::count)> cfs{};
	bool open{false};

	rocksdb::ColumnFamilyHandle* handle(ColumnFamilyId id) const
	{
		const auto index = static_cast<std::size_t>(id);
		if (index >= cfs.size())
		{
			return nullptr;
		}
		return cfs[index].get();
	}

	std::vector<rocksdb::ColumnFamilyHandle*> allHandles() const
	{
		std::vector<rocksdb::ColumnFamilyHandle*> handles;
		handles.reserve(cfs.size() + 1);
		if (default_cf)
		{
			handles.push_back(default_cf.get());
		}
		for (const auto& cf : cfs)
		{
			if (cf)
			{
				handles.push_back(cf.get());
			}
		}
		return handles;
	}
};

Database::Database() = default;

Database::~Database()
{
	(void)close();
}

Result<std::unique_ptr<Database>> Database::open(
	const std::string& path,
	const DatabaseOptions& options)
{
	rocksdb::DBOptions db_options;
	db_options.create_if_missing = options.create_if_missing;
	db_options.create_missing_column_families = true;
	db_options.max_background_jobs = static_cast<int>(options.max_background_jobs);

	std::vector<std::string> existing_names;
	const auto list_status = rocksdb::DB::ListColumnFamilies(db_options, path, &existing_names);
	const bool has_existing_database =
		std::filesystem::exists(std::filesystem::path(path) / "CURRENT");

	std::vector<std::string> names;
	if (list_status.ok())
	{
		names.push_back("default");
		for (const auto& existing : existing_names)
		{
			if (existing == "default")
			{
				continue;
			}
			names.push_back(existing);
		}
		for (const auto* required : kColumnFamilyNames)
		{
			if (std::string_view(required) == "default")
			{
				continue;
			}
			bool found = false;
			for (const auto& name : names)
			{
				if (name == required)
				{
					found = true;
					break;
				}
			}
			if (!found)
			{
				names.emplace_back(required);
			}
		}
	}
	else if (list_status.IsNotFound() || !has_existing_database)
	{
		for (const auto* name : kColumnFamilyNames)
		{
			names.emplace_back(name);
		}
	}
	else
	{
		return makeError(mapRocksError(list_status), list_status.ToString());
	}

	std::vector<rocksdb::ColumnFamilyDescriptor> descriptors;
	descriptors.reserve(names.size());
	for (const auto& name : names)
	{
		rocksdb::ColumnFamilyOptions cf_options;
		descriptors.emplace_back(name, cf_options);
	}

	std::vector<rocksdb::ColumnFamilyHandle*> raw_handles;
	rocksdb::DB* raw_db = nullptr;
	const auto open_status = rocksdb::DB::Open(db_options, path, descriptors, &raw_handles, &raw_db);
	if (!open_status.ok())
	{
		for (auto* handle : raw_handles)
		{
			delete handle;
		}
		delete raw_db;
		return makeError(mapRocksError(open_status), open_status.ToString());
	}

	auto impl = std::make_unique<Impl>();
	impl->db.reset(raw_db);
	for (std::size_t i = 0; i < raw_handles.size(); ++i)
	{
		std::unique_ptr<rocksdb::ColumnFamilyHandle> handle(raw_handles[i]);
		if (names[i] == "default")
		{
			impl->default_cf = std::move(handle);
			continue;
		}
		for (std::size_t cf_index = 0; cf_index < static_cast<std::size_t>(ColumnFamilyId::count); ++cf_index)
		{
			const auto* cf_name = columnFamilyName(static_cast<ColumnFamilyId>(cf_index));
			if (cf_name != nullptr && names[i] == cf_name)
			{
				impl->cfs[cf_index] = std::move(handle);
				break;
			}
		}
	}

	if (!impl->default_cf)
	{
		impl->cfs = {};
		impl->db.reset();
		return makeError(ErrorCode::invalid_state, "default column family handle missing");
	}
	for (const auto& cf : impl->cfs)
	{
		if (!cf)
		{
			impl->cfs = {};
			impl->db.reset();
			return makeError(ErrorCode::invalid_state, "required column family handle missing");
		}
	}

	impl->open = true;
	auto database = std::make_unique<Database>();
	database->impl_ = std::move(impl);
	return database;
}

Status Database::close()
{
	if (!impl_ || !impl_->open)
	{
		return Status::success();
	}
	impl_->open = false;
	impl_->cfs = {};
	impl_->default_cf.reset();
	impl_->db.reset();
	return Status::success();
}

bool Database::isOpen() const noexcept
{
	return impl_ && impl_->open && impl_->db != nullptr;
}

Status Database::put(
	ColumnFamilyId cf,
	std::span<const std::byte> key,
	std::span<const std::byte> value,
	bool sync)
{
	if (!isOpen())
	{
		return Status::error(ErrorCode::closed, "database is not open");
	}
	auto* handle = impl_->handle(cf);
	if (!handle)
	{
		return Status::error(ErrorCode::invalid_argument, "invalid column family");
	}
	rocksdb::WriteOptions write_options;
	write_options.sync = sync;
	return mapRocksStatus(impl_->db->Put(write_options, handle, toSlice(key), toSlice(value)));
}

Result<std::vector<std::byte>> Database::get(
	ColumnFamilyId cf,
	std::span<const std::byte> key) const
{
	if (!isOpen())
	{
		return makeError(ErrorCode::closed, "database is not open");
	}
	auto* handle = impl_->handle(cf);
	if (!handle)
	{
		return makeError(ErrorCode::invalid_argument, "invalid column family");
	}
	rocksdb::ReadOptions read_options;
	std::string value;
	const auto status = impl_->db->Get(read_options, handle, toSlice(key), &value);
	if (!status.ok())
	{
		return makeError(mapRocksError(status), status.ToString());
	}
	std::vector<std::byte> bytes(value.size());
	for (std::size_t i = 0; i < value.size(); ++i)
	{
		bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(value[i]));
	}
	return bytes;
}

Result<bool> Database::exists(
	ColumnFamilyId cf,
	std::span<const std::byte> key) const
{
	if (!isOpen())
	{
		return makeError(ErrorCode::closed, "database is not open");
	}
	auto* handle = impl_->handle(cf);
	if (!handle)
	{
		return makeError(ErrorCode::invalid_argument, "invalid column family");
	}
	rocksdb::ReadOptions read_options;
	std::string value;
	const auto status = impl_->db->Get(read_options, handle, toSlice(key), &value);
	if (status.ok())
	{
		return true;
	}
	if (status.IsNotFound())
	{
		return false;
	}
	return makeError(mapRocksError(status), status.ToString());
}

Status Database::erase(ColumnFamilyId cf, std::span<const std::byte> key, bool sync)
{
	if (!isOpen())
	{
		return Status::error(ErrorCode::closed, "database is not open");
	}
	auto* handle = impl_->handle(cf);
	if (!handle)
	{
		return Status::error(ErrorCode::invalid_argument, "invalid column family");
	}
	rocksdb::WriteOptions write_options;
	write_options.sync = sync;
	return mapRocksStatus(impl_->db->Delete(write_options, handle, toSlice(key)));
}

Status Database::write(rocksdb::WriteBatch& batch, bool sync)
{
	if (!isOpen())
	{
		return Status::error(ErrorCode::closed, "database is not open");
	}
	rocksdb::WriteOptions write_options;
	write_options.sync = sync;
	return mapRocksStatus(impl_->db->Write(write_options, &batch));
}

void Database::appendPut(
	rocksdb::WriteBatch& batch,
	ColumnFamilyId cf,
	std::span<const std::byte> key,
	std::span<const std::byte> value) const
{
	if (!isOpen())
	{
		return;
	}
	auto* handle = impl_->handle(cf);
	if (handle == nullptr)
	{
		return;
	}
	batch.Put(handle, toSlice(key), toSlice(value));
}

void Database::appendPut(
	rocksdb::WriteBatch& batch,
	ColumnFamilyId cf,
	std::string_view key,
	std::string_view value) const
{
	if (!isOpen())
	{
		return;
	}
	auto* handle = impl_->handle(cf);
	if (handle == nullptr)
	{
		return;
	}
	batch.Put(handle, toSlice(key), toSlice(value));
}

Result<std::vector<std::pair<std::string, std::string>>> Database::scan(ColumnFamilyId cf) const
{
	if (!isOpen())
	{
		return makeError(ErrorCode::closed, "database is not open");
	}
	auto* handle = impl_->handle(cf);
	if (!handle)
	{
		return makeError(ErrorCode::invalid_argument, "invalid column family");
	}
	rocksdb::ReadOptions read_options;
	std::unique_ptr<rocksdb::Iterator> iterator(impl_->db->NewIterator(read_options, handle));
	std::vector<std::pair<std::string, std::string>> result;
	for (iterator->SeekToFirst(); iterator->Valid(); iterator->Next())
	{
		result.emplace_back(iterator->key().ToString(), iterator->value().ToString());
	}
	const auto status = iterator->status();
	if (!status.ok())
	{
		return makeError(mapRocksError(status), status.ToString());
	}
	return result;
}

Status Database::flush()
{
	if (!isOpen())
	{
		return Status::error(ErrorCode::closed, "database is not open");
	}
	rocksdb::FlushOptions flush_options;
	flush_options.wait = true;
	return mapRocksStatus(impl_->db->Flush(flush_options, impl_->allHandles()));
}

} // namespace catena::validator
