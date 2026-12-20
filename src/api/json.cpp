#include "api/json.hpp"

#include <cstdint>
#include <utility>

namespace catena::api {

namespace {

using validator::ErrorCode;
using validator::makeError;
using validator::Result;
using validator::Status;

constexpr int kMaxDepth = 32;

void appendUtf8(std::string& out, std::uint32_t code_point)
{
	if (code_point <= 0x7FU)
	{
		out.push_back(static_cast<char>(code_point));
	}
	else if (code_point <= 0x7FFU)
	{
		out.push_back(static_cast<char>(0xC0U | (code_point >> 6U)));
		out.push_back(static_cast<char>(0x80U | (code_point & 0x3FU)));
	}
	else if (code_point <= 0xFFFFU)
	{
		out.push_back(static_cast<char>(0xE0U | (code_point >> 12U)));
		out.push_back(static_cast<char>(0x80U | ((code_point >> 6U) & 0x3FU)));
		out.push_back(static_cast<char>(0x80U | (code_point & 0x3FU)));
	}
	else
	{
		out.push_back(static_cast<char>(0xF0U | (code_point >> 18U)));
		out.push_back(static_cast<char>(0x80U | ((code_point >> 12U) & 0x3FU)));
		out.push_back(static_cast<char>(0x80U | ((code_point >> 6U) & 0x3FU)));
		out.push_back(static_cast<char>(0x80U | (code_point & 0x3FU)));
	}
}

int hexDigit(char value)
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

class Parser {
public:
	explicit Parser(std::string_view input) : input_(input) {}

	Result<JsonValue> parseDocument()
	{
		skipWhitespace();
		auto value = parseValue(0);
		if (!value)
		{
			return value;
		}
		skipWhitespace();
		if (position_ != input_.size())
		{
			return makeError(ErrorCode::invalid_argument, "trailing content after JSON value");
		}
		return value;
	}

private:
	void skipWhitespace()
	{
		while (position_ < input_.size())
		{
			const char c = input_[position_];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
			{
				++position_;
				continue;
			}
			break;
		}
	}

	Result<JsonValue> parseValue(int depth)
	{
		if (depth > kMaxDepth)
		{
			return makeError(ErrorCode::invalid_argument, "JSON nesting exceeds maximum depth");
		}
		skipWhitespace();
		if (position_ >= input_.size())
		{
			return makeError(ErrorCode::invalid_argument, "unexpected end of JSON input");
		}
		const char c = input_[position_];
		if (c == '{')
		{
			return parseObject(depth);
		}
		if (c == '[')
		{
			return parseArray(depth);
		}
		if (c == '"')
		{
			auto text = parseString();
			if (!text)
			{
				return std::unexpected(text.error());
			}
			return JsonValue::makeString(std::move(*text));
		}
		if (c == 't')
		{
			return parseLiteral("true", JsonValue::makeBool(true));
		}
		if (c == 'f')
		{
			return parseLiteral("false", JsonValue::makeBool(false));
		}
		if (c == 'n')
		{
			return parseLiteral("null", JsonValue::makeNull());
		}
		if (c == '-' || (c >= '0' && c <= '9'))
		{
			return parseNumber();
		}
		return makeError(ErrorCode::invalid_argument, "invalid JSON value");
	}

	Result<JsonValue> parseLiteral(std::string_view literal, JsonValue value)
	{
		if (input_.substr(position_, literal.size()) != literal)
		{
			return makeError(ErrorCode::invalid_argument, "invalid JSON literal");
		}
		position_ += literal.size();
		return value;
	}

	Result<JsonValue> parseObject(int depth)
	{
		++position_;
		std::map<std::string, JsonValue> members;
		skipWhitespace();
		if (position_ < input_.size() && input_[position_] == '}')
		{
			++position_;
			return JsonValue::makeObject(std::move(members));
		}
		while (true)
		{
			skipWhitespace();
			if (position_ >= input_.size() || input_[position_] != '"')
			{
				return makeError(ErrorCode::invalid_argument, "JSON object key must be a string");
			}
			auto key = parseString();
			if (!key)
			{
				return std::unexpected(key.error());
			}
			skipWhitespace();
			if (position_ >= input_.size() || input_[position_] != ':')
			{
				return makeError(ErrorCode::invalid_argument, "expected ':' after JSON object key");
			}
			++position_;
			auto value = parseValue(depth + 1);
			if (!value)
			{
				return value;
			}
			if (members.contains(*key))
			{
				return makeError(ErrorCode::invalid_argument, "duplicate JSON object key");
			}
			members.emplace(std::move(*key), std::move(*value));
			skipWhitespace();
			if (position_ >= input_.size())
			{
				return makeError(ErrorCode::invalid_argument, "unterminated JSON object");
			}
			if (input_[position_] == ',')
			{
				++position_;
				continue;
			}
			if (input_[position_] == '}')
			{
				++position_;
				return JsonValue::makeObject(std::move(members));
			}
			return makeError(ErrorCode::invalid_argument, "expected ',' or '}' in JSON object");
		}
	}

	Result<JsonValue> parseArray(int depth)
	{
		++position_;
		std::vector<JsonValue> items;
		skipWhitespace();
		if (position_ < input_.size() && input_[position_] == ']')
		{
			++position_;
			return JsonValue::makeArray(std::move(items));
		}
		while (true)
		{
			auto value = parseValue(depth + 1);
			if (!value)
			{
				return value;
			}
			items.push_back(std::move(*value));
			skipWhitespace();
			if (position_ >= input_.size())
			{
				return makeError(ErrorCode::invalid_argument, "unterminated JSON array");
			}
			if (input_[position_] == ',')
			{
				++position_;
				continue;
			}
			if (input_[position_] == ']')
			{
				++position_;
				return JsonValue::makeArray(std::move(items));
			}
			return makeError(ErrorCode::invalid_argument, "expected ',' or ']' in JSON array");
		}
	}

	Result<std::string> parseString()
	{
		++position_;
		std::string result;
		while (position_ < input_.size())
		{
			const char c = input_[position_++];
			if (c == '"')
			{
				return result;
			}
			if (static_cast<unsigned char>(c) < 0x20U)
			{
				return makeError(ErrorCode::invalid_argument, "unescaped control character in JSON string");
			}
			if (c != '\\')
			{
				result.push_back(c);
				continue;
			}
			if (position_ >= input_.size())
			{
				return makeError(ErrorCode::invalid_argument, "unterminated JSON escape");
			}
			const char escaped = input_[position_++];
			switch (escaped)
			{
			case '"':
				result.push_back('"');
				break;
			case '\\':
				result.push_back('\\');
				break;
			case '/':
				result.push_back('/');
				break;
			case 'b':
				result.push_back('\b');
				break;
			case 'f':
				result.push_back('\f');
				break;
			case 'n':
				result.push_back('\n');
				break;
			case 'r':
				result.push_back('\r');
				break;
			case 't':
				result.push_back('\t');
				break;
			case 'u':
			{
				const auto code_point = parseUnicodeEscape();
				if (!code_point)
				{
					return std::unexpected(code_point.error());
				}
				appendUtf8(result, *code_point);
				break;
			}
			default:
				return makeError(ErrorCode::invalid_argument, "invalid JSON escape sequence");
			}
		}
		return makeError(ErrorCode::invalid_argument, "unterminated JSON string");
	}

	Result<std::uint32_t> parseHex4()
	{
		if (position_ + 4U > input_.size())
		{
			return makeError(ErrorCode::invalid_argument, "truncated unicode escape");
		}
		std::uint32_t value = 0;
		for (int i = 0; i < 4; ++i)
		{
			const int digit = hexDigit(input_[position_++]);
			if (digit < 0)
			{
				return makeError(ErrorCode::invalid_argument, "invalid unicode escape");
			}
			value = (value << 4U) | static_cast<std::uint32_t>(digit);
		}
		return value;
	}

	Result<std::uint32_t> parseUnicodeEscape()
	{
		const auto first = parseHex4();
		if (!first)
		{
			return first;
		}
		if (*first >= 0xD800U && *first <= 0xDBFFU)
		{
			if (position_ + 2U > input_.size()
				|| input_[position_] != '\\'
				|| input_[position_ + 1U] != 'u')
			{
				return makeError(ErrorCode::invalid_argument, "missing low surrogate in unicode escape");
			}
			position_ += 2U;
			const auto second = parseHex4();
			if (!second)
			{
				return second;
			}
			if (*second < 0xDC00U || *second > 0xDFFFU)
			{
				return makeError(ErrorCode::invalid_argument, "invalid low surrogate in unicode escape");
			}
			return 0x10000U
				+ ((*first - 0xD800U) << 10U)
				+ (*second - 0xDC00U);
		}
		if (*first >= 0xDC00U && *first <= 0xDFFFU)
		{
			return makeError(ErrorCode::invalid_argument, "unexpected low surrogate in unicode escape");
		}
		return first;
	}

	Result<JsonValue> parseNumber()
	{
		const std::size_t start = position_;
		if (input_[position_] == '-')
		{
			++position_;
		}
		if (position_ >= input_.size())
		{
			return makeError(ErrorCode::invalid_argument, "invalid JSON number");
		}
		if (input_[position_] == '0')
		{
			++position_;
		}
		else if (input_[position_] >= '1' && input_[position_] <= '9')
		{
			while (position_ < input_.size()
				&& input_[position_] >= '0'
				&& input_[position_] <= '9')
			{
				++position_;
			}
		}
		else
		{
			return makeError(ErrorCode::invalid_argument, "invalid JSON number");
		}
		if (position_ < input_.size() && input_[position_] == '.')
		{
			++position_;
			if (position_ >= input_.size()
				|| input_[position_] < '0'
				|| input_[position_] > '9')
			{
				return makeError(ErrorCode::invalid_argument, "invalid JSON number fraction");
			}
			while (position_ < input_.size()
				&& input_[position_] >= '0'
				&& input_[position_] <= '9')
			{
				++position_;
			}
		}
		if (position_ < input_.size()
			&& (input_[position_] == 'e' || input_[position_] == 'E'))
		{
			++position_;
			if (position_ < input_.size()
				&& (input_[position_] == '+' || input_[position_] == '-'))
			{
				++position_;
			}
			if (position_ >= input_.size()
				|| input_[position_] < '0'
				|| input_[position_] > '9')
			{
				return makeError(ErrorCode::invalid_argument, "invalid JSON number exponent");
			}
			while (position_ < input_.size()
				&& input_[position_] >= '0'
				&& input_[position_] <= '9')
			{
				++position_;
			}
		}
		return JsonValue::makeNumber(std::string(input_.substr(start, position_ - start)));
	}

	std::string_view input_;
	std::size_t position_{0};
};

void dumpString(std::string& out, const std::string& value)
{
	static constexpr char kHexDigits[] = "0123456789abcdef";
	out.push_back('"');
	for (const char raw : value)
	{
		const auto c = static_cast<unsigned char>(raw);
		switch (c)
		{
		case '"':
			out.append("\\\"");
			break;
		case '\\':
			out.append("\\\\");
			break;
		case '\b':
			out.append("\\b");
			break;
		case '\f':
			out.append("\\f");
			break;
		case '\n':
			out.append("\\n");
			break;
		case '\r':
			out.append("\\r");
			break;
		case '\t':
			out.append("\\t");
			break;
		default:
			if (c < 0x20U)
			{
				out.append("\\u00");
				out.push_back(kHexDigits[(c >> 4U) & 0x0FU]);
				out.push_back(kHexDigits[c & 0x0FU]);
			}
			else
			{
				out.push_back(static_cast<char>(c));
			}
			break;
		}
	}
	out.push_back('"');
}

void dumpValue(std::string& out, const JsonValue& value)
{
	switch (value.type())
	{
	case JsonValue::Type::null_value:
		out.append("null");
		break;
	case JsonValue::Type::boolean:
		out.append(value.boolValue() ? "true" : "false");
		break;
	case JsonValue::Type::number:
		out.append(value.numberRaw());
		break;
	case JsonValue::Type::string:
		dumpString(out, value.stringValue());
		break;
	case JsonValue::Type::array:
	{
		out.push_back('[');
		bool first = true;
		for (const auto& item : value.arrayItems())
		{
			if (!first)
			{
				out.push_back(',');
			}
			first = false;
			dumpValue(out, item);
		}
		out.push_back(']');
		break;
	}
	case JsonValue::Type::object:
	{
		out.push_back('{');
		bool first = true;
		for (const auto& [key, member] : value.members())
		{
			if (!first)
			{
				out.push_back(',');
			}
			first = false;
			dumpString(out, key);
			out.push_back(':');
			dumpValue(out, member);
		}
		out.push_back('}');
		break;
	}
	}
}

} // namespace

JsonValue JsonValue::makeNull()
{
	return JsonValue{};
}

JsonValue JsonValue::makeBool(bool value)
{
	JsonValue result;
	result.type_ = Type::boolean;
	result.bool_ = value;
	return result;
}

JsonValue JsonValue::makeNumber(std::string raw)
{
	JsonValue result;
	result.type_ = Type::number;
	result.string_ = std::move(raw);
	return result;
}

JsonValue JsonValue::makeString(std::string value)
{
	JsonValue result;
	result.type_ = Type::string;
	result.string_ = std::move(value);
	return result;
}

JsonValue JsonValue::makeArray(std::vector<JsonValue> values)
{
	JsonValue result;
	result.type_ = Type::array;
	result.array_ = std::move(values);
	return result;
}

JsonValue JsonValue::makeObject(std::map<std::string, JsonValue> members)
{
	JsonValue result;
	result.type_ = Type::object;
	result.object_ = std::move(members);
	return result;
}

Result<JsonValue> JsonValue::parse(std::string_view text)
{
	Parser parser(text);
	return parser.parseDocument();
}

std::string JsonValue::dump() const
{
	std::string out;
	dumpValue(out, *this);
	return out;
}

const JsonValue* JsonValue::member(std::string_view key) const noexcept
{
	if (type_ != Type::object)
	{
		return nullptr;
	}
	const auto it = object_.find(std::string(key));
	if (it == object_.end())
	{
		return nullptr;
	}
	return &it->second;
}

} // namespace catena::api
