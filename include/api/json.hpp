/*
 * @file json.hpp
 * @brief Minimal strict JSON value, parser, and serializer for the validator API.
 */

#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "validator/core/status.hpp"

namespace catena::api {

/// @brief Small immutable-style JSON tree used by the HTTP API.
class JsonValue {
public:
	enum class Type {
		null_value,
		boolean,
		number,
		string,
		array,
		object,
	};

	JsonValue() = default;

	[[nodiscard]] static JsonValue makeNull();
	[[nodiscard]] static JsonValue makeBool(bool value);
	[[nodiscard]] static JsonValue makeNumber(std::string raw);
	[[nodiscard]] static JsonValue makeString(std::string value);
	[[nodiscard]] static JsonValue makeArray(std::vector<JsonValue> values);
	[[nodiscard]] static JsonValue makeObject(std::map<std::string, JsonValue> members);

	/// @brief Parses a complete JSON document, rejecting trailing content.
	[[nodiscard]] static validator::Result<JsonValue> parse(std::string_view text);

	/// @brief Serializes the value as compact JSON.
	[[nodiscard]] std::string dump() const;

	[[nodiscard]] Type type() const noexcept { return type_; }
	[[nodiscard]] bool isNull() const noexcept { return type_ == Type::null_value; }
	[[nodiscard]] bool isBool() const noexcept { return type_ == Type::boolean; }
	[[nodiscard]] bool isNumber() const noexcept { return type_ == Type::number; }
	[[nodiscard]] bool isString() const noexcept { return type_ == Type::string; }
	[[nodiscard]] bool isArray() const noexcept { return type_ == Type::array; }
	[[nodiscard]] bool isObject() const noexcept { return type_ == Type::object; }

	[[nodiscard]] bool boolValue() const noexcept { return bool_; }
	[[nodiscard]] const std::string& stringValue() const noexcept { return string_; }
	[[nodiscard]] const std::string& numberRaw() const noexcept { return string_; }
	[[nodiscard]] const std::vector<JsonValue>& arrayItems() const noexcept { return array_; }
	[[nodiscard]] const std::map<std::string, JsonValue>& members() const noexcept { return object_; }

	/// @brief Returns an object member or nullptr when absent or not an object.
	[[nodiscard]] const JsonValue* member(std::string_view key) const noexcept;

private:
	Type type_{Type::null_value};
	bool bool_{false};
	std::string string_;
	std::vector<JsonValue> array_;
	std::map<std::string, JsonValue> object_;
};

} // namespace catena::api
