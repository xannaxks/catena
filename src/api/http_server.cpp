#include "api/http_server.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "api/json.hpp"

namespace catena::api {

namespace {

constexpr std::size_t kMaxHeaderBytes = 16U * 1024U;
constexpr std::size_t kMaxBodyBytes = 64U * 1024U;
constexpr int kSocketTimeoutSeconds = 5;

const char* reasonPhrase(int status)
{
	switch (status)
	{
	case 200: return "OK";
	case 201: return "Created";
	case 202: return "Accepted";
	case 204: return "No Content";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 409: return "Conflict";
	case 413: return "Payload Too Large";
	case 415: return "Unsupported Media Type";
	case 422: return "Unprocessable Entity";
	case 429: return "Too Many Requests";
	case 431: return "Request Header Fields Too Large";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 503: return "Service Unavailable";
	default: return "Unknown";
	}
}

std::string toLower(std::string_view value)
{
	std::string result;
	result.reserve(value.size());
	for (const char c : value)
	{
		if (c >= 'A' && c <= 'Z')
		{
			result.push_back(static_cast<char>(c - 'A' + 'a'));
		}
		else
		{
			result.push_back(c);
		}
	}
	return result;
}

std::string_view trim(std::string_view value)
{
	while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
	{
		value.remove_prefix(1);
	}
	while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
	{
		value.remove_suffix(1);
	}
	return value;
}

bool parseSize(std::string_view text, std::size_t& value)
{
	if (text.empty())
	{
		return false;
	}
	std::size_t result = 0;
	for (const char c : text)
	{
		if (c < '0' || c > '9')
		{
			return false;
		}
		const auto digit = static_cast<std::size_t>(c - '0');
		if (result > (static_cast<std::size_t>(-1) - digit) / 10U)
		{
			return false;
		}
		result = result * 10U + digit;
	}
	value = result;
	return true;
}

bool sendAll(int fd, std::string_view data)
{
	std::size_t offset = 0;
	while (offset < data.size())
	{
		const ssize_t sent = ::send(
			fd,
			data.data() + offset,
			data.size() - offset,
			MSG_NOSIGNAL);
		if (sent > 0)
		{
			offset += static_cast<std::size_t>(sent);
			continue;
		}
		if (sent < 0 && errno == EINTR)
		{
			continue;
		}
		return false;
	}
	return true;
}

HttpResponse simpleError(int status, std::string code, std::string message)
{
	std::map<std::string, JsonValue> error{
		{"code", JsonValue::makeString(std::move(code))},
		{"message", JsonValue::makeString(std::move(message))},
	};
	std::map<std::string, JsonValue> root{
		{"error", JsonValue::makeObject(std::move(error))},
	};
	HttpResponse response;
	response.status = status;
	response.body = JsonValue::makeObject(std::move(root)).dump();
	return response;
}

} // namespace

HttpServer::HttpServer(std::string host, std::uint16_t port, HttpHandler handler)
	: host_(std::move(host))
	, requested_port_(port)
	, handler_(std::move(handler))
{
}

HttpServer::~HttpServer()
{
	stop();
}

validator::Status HttpServer::start()
{
	if (running_.load(std::memory_order_acquire))
	{
		return validator::Status::error(
			validator::ErrorCode::invalid_state,
			"HTTP server already running");
	}
	if (!handler_)
	{
		return validator::Status::error(
			validator::ErrorCode::invalid_argument,
			"HTTP server requires a request handler");
	}

	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_PASSIVE;

	const std::string port_text = std::to_string(requested_port_);
	addrinfo* results = nullptr;
	const int lookup = getaddrinfo(
		host_.empty() ? nullptr : host_.c_str(),
		port_text.c_str(),
		&hints,
		&results);
	if (lookup != 0 || results == nullptr)
	{
		return validator::Status::error(
			validator::ErrorCode::io_error,
			std::string("failed to resolve HTTP listen address: ") + gai_strerror(lookup));
	}

	int fd = -1;
	for (auto* entry = results; entry != nullptr; entry = entry->ai_next)
	{
		const int candidate = ::socket(
			entry->ai_family,
			entry->ai_socktype | SOCK_CLOEXEC,
			entry->ai_protocol);
		if (candidate < 0)
		{
			continue;
		}
		int reuse = 1;
		(void)::setsockopt(candidate, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
		if (::bind(candidate, entry->ai_addr, entry->ai_addrlen) == 0
			&& ::listen(candidate, 128) == 0)
		{
			fd = candidate;
			break;
		}
		::close(candidate);
	}
	freeaddrinfo(results);

	if (fd < 0)
	{
		return validator::Status::error(
			validator::ErrorCode::io_error,
			std::string("failed to bind HTTP listener: ") + std::strerror(errno));
	}

	sockaddr_storage address{};
	socklen_t length = sizeof(address);
	if (::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0)
	{
		if (address.ss_family == AF_INET)
		{
			bound_port_ = ntohs(reinterpret_cast<sockaddr_in*>(&address)->sin_port);
		}
		else if (address.ss_family == AF_INET6)
		{
			bound_port_ = ntohs(reinterpret_cast<sockaddr_in6*>(&address)->sin6_port);
		}
	}
	if (bound_port_ == 0)
	{
		bound_port_ = requested_port_;
	}

	listen_fd_ = fd;
	stop_requested_.store(false, std::memory_order_release);
	running_.store(true, std::memory_order_release);
	try
	{
		thread_ = std::thread(&HttpServer::run, this);
	}
	catch (const std::exception& error)
	{
		running_.store(false, std::memory_order_release);
		::close(listen_fd_);
		listen_fd_ = -1;
		return validator::Status::error(
			validator::ErrorCode::invalid_state,
			std::string("failed to start HTTP server thread: ") + error.what());
	}
	return validator::Status::success();
}

void HttpServer::stop()
{
	stop_requested_.store(true, std::memory_order_release);
	if (thread_.joinable())
	{
		thread_.join();
	}
	if (listen_fd_ >= 0)
	{
		::close(listen_fd_);
		listen_fd_ = -1;
	}
	running_.store(false, std::memory_order_release);
}

void HttpServer::run()
{
	while (!stop_requested_.load(std::memory_order_acquire))
	{
		pollfd entry{};
		entry.fd = listen_fd_;
		entry.events = POLLIN;
		const int ready = ::poll(&entry, 1, 100);
		if (ready <= 0)
		{
			continue;
		}
		if ((entry.revents & POLLIN) == 0)
		{
			continue;
		}
		const int client = ::accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
		if (client < 0)
		{
			if (errno == EINTR)
			{
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK)
			{
				continue;
			}
			continue;
		}
		handleClient(client);
		::close(client);
	}
}

void HttpServer::handleClient(int fd)
{
	timeval timeout{};
	timeout.tv_sec = kSocketTimeoutSeconds;
	(void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	(void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

	std::string buffer;
	buffer.reserve(1024);
	std::size_t header_end = std::string::npos;
	while (header_end == std::string::npos)
	{
		char chunk[2048];
		const ssize_t received = ::recv(fd, chunk, sizeof(chunk), 0);
		if (received > 0)
		{
			buffer.append(chunk, static_cast<std::size_t>(received));
			if (buffer.size() > kMaxHeaderBytes + kMaxBodyBytes)
			{
				writeResponse(fd, simpleError(413, "payload_too_large", "request exceeds maximum size"));
				return;
			}
			header_end = buffer.find("\r\n\r\n");
			if (header_end == std::string::npos && buffer.size() > kMaxHeaderBytes)
			{
				writeResponse(fd, simpleError(431, "headers_too_large", "request headers exceed maximum size"));
				return;
			}
			continue;
		}
		if (received < 0 && errno == EINTR)
		{
			continue;
		}
		if (buffer.empty())
		{
			return;
		}
		writeResponse(fd, simpleError(400, "malformed_request", "incomplete HTTP request"));
		return;
	}

	HttpRequest request;
	int error_status = 400;
	if (!parseRequest(buffer, request, error_status))
	{
		writeResponse(fd, simpleError(error_status, "malformed_request", "malformed HTTP request"));
		return;
	}

	std::size_t content_length = 0;
	if (const auto* length_header = request.header("content-length"))
	{
		if (!parseSize(*length_header, content_length) || content_length > kMaxBodyBytes)
		{
			writeResponse(fd, simpleError(413, "payload_too_large", "invalid or oversized Content-Length"));
			return;
		}
	}
	const std::size_t body_start = header_end + 4U;
	if (request.body.size() < content_length)
	{
		while (request.body.size() < content_length)
		{
			char chunk[4096];
			const auto remaining = content_length - request.body.size();
			const ssize_t received = ::recv(
				fd,
				chunk,
				std::min(sizeof(chunk), remaining),
				0);
			if (received > 0)
			{
				request.body.append(chunk, static_cast<std::size_t>(received));
				continue;
			}
			if (received < 0 && errno == EINTR)
			{
				continue;
			}
			writeResponse(fd, simpleError(400, "malformed_request", "incomplete HTTP body"));
			return;
		}
	}
	else if (request.body.size() > content_length)
	{
		request.body.resize(content_length);
	}
	if (body_start > buffer.size())
	{
		request.body.clear();
	}

	HttpResponse response;
	try
	{
		response = handler_(request);
	}
	catch (const std::exception&)
	{
		response = simpleError(500, "internal_error", "internal server error");
	}
	catch (...)
	{
		response = simpleError(500, "internal_error", "internal server error");
	}
	writeResponse(fd, response);
}

bool HttpServer::parseRequest(
	const std::string& raw,
	HttpRequest& request,
	int& error_status) const
{
	const auto header_end = raw.find("\r\n\r\n");
	if (header_end == std::string::npos)
	{
		error_status = 400;
		return false;
	}
	const std::string_view headers_text(raw.data(), header_end);
	const auto line_end = headers_text.find("\r\n");
	const std::string_view request_line = line_end == std::string_view::npos
		? headers_text
		: headers_text.substr(0, line_end);

	const auto first_space = request_line.find(' ');
	const auto second_space = request_line.find(' ', first_space == std::string_view::npos ? 0 : first_space + 1);
	if (first_space == std::string_view::npos
		|| second_space == std::string_view::npos
		|| first_space == 0
		|| second_space == first_space + 1)
	{
		error_status = 400;
		return false;
	}
	request.method = std::string(request_line.substr(0, first_space));
	request.target = std::string(request_line.substr(
		first_space + 1,
		second_space - first_space - 1));
	const std::string_view version = request_line.substr(second_space + 1);
	if (version != "HTTP/1.1" && version != "HTTP/1.0")
	{
		error_status = 400;
		return false;
	}
	if (request.method != "GET"
		&& request.method != "POST"
		&& request.method != "OPTIONS")
	{
		error_status = 405;
		return false;
	}

	const auto query_pos = request.target.find('?');
	if (query_pos == std::string::npos)
	{
		request.path = request.target;
	}
	else
	{
		request.path = request.target.substr(0, query_pos);
		request.query = request.target.substr(query_pos + 1);
	}

	if (line_end != std::string_view::npos)
	{
		std::size_t offset = line_end + 2U;
		while (offset < headers_text.size())
		{
			const auto next = headers_text.find("\r\n", offset);
			const auto end = next == std::string_view::npos ? headers_text.size() : next;
			const std::string_view line = headers_text.substr(offset, end - offset);
			const auto colon = line.find(':');
			if (colon == std::string_view::npos || colon == 0)
			{
				error_status = 400;
				return false;
			}
			const std::string name = toLower(trim(line.substr(0, colon)));
			const std::string value(trim(line.substr(colon + 1)));
			if (request.headers.contains(name))
			{
				error_status = 400;
				return false;
			}
			request.headers.emplace(name, value);
			offset = end + 2U;
		}
	}

	if (request.header("transfer-encoding") != nullptr)
	{
		error_status = 501;
		return false;
	}
	request.body = raw.substr(header_end + 4U);
	return true;
}

void HttpServer::writeResponse(int fd, const HttpResponse& response) const
{
	std::string headers;
	headers.reserve(256);
	headers.append("HTTP/1.1 ");
	headers.append(std::to_string(response.status));
	headers.push_back(' ');
	headers.append(reasonPhrase(response.status));
	headers.append("\r\n");

	bool has_content_type = false;
	for (const auto& [name, value] : response.headers)
	{
		if (toLower(name) == "content-length")
		{
			continue;
		}
		if (toLower(name) == "content-type")
		{
			has_content_type = true;
		}
		headers.append(name);
		headers.append(": ");
		headers.append(value);
		headers.append("\r\n");
	}
	if (!has_content_type && response.status != 204)
	{
		headers.append("Content-Type: application/json; charset=utf-8\r\n");
	}
	headers.append("Content-Length: ");
	headers.append(std::to_string(response.body.size()));
	headers.append("\r\n");
	headers.append("Connection: close\r\n");
	headers.append("\r\n");
	headers.append(response.body);
	(void)sendAll(fd, headers);
}

} // namespace catena::api
