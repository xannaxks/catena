/*
 * @file http_server.hpp
 * @brief Minimal single-threaded HTTP/1.1 server for the validator API.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <thread>

#include "validator/core/status.hpp"

namespace catena::api {

/// @brief Parsed HTTP request passed to the application handler.
struct HttpRequest {
	std::string method;
	std::string target;
	std::string path;
	std::string query;
	std::map<std::string, std::string> headers;
	std::string body;

	[[nodiscard]] const std::string* header(std::string_view name) const noexcept
	{
		const auto it = headers.find(std::string(name));
		return it == headers.end() ? nullptr : &it->second;
	}
};

/// @brief HTTP response produced by the application handler.
struct HttpResponse {
	int status{200};
	std::map<std::string, std::string> headers;
	std::string body;
};

using HttpHandler = std::function<HttpResponse(const HttpRequest&)>;

/// @brief Accepts TCP connections, parses one HTTP request, and writes one response.
class HttpServer {
public:
	HttpServer(std::string host, std::uint16_t port, HttpHandler handler);
	~HttpServer();

	HttpServer(const HttpServer&) = delete;
	HttpServer& operator=(const HttpServer&) = delete;

	/// @brief Binds the listener and starts the accept thread.
	[[nodiscard]] validator::Status start();

	/// @brief Stops the accept thread and closes the listener.
	void stop();

	[[nodiscard]] std::uint16_t boundPort() const noexcept { return bound_port_; }
	[[nodiscard]] bool running() const noexcept { return running_.load(std::memory_order_acquire); }

private:
	void run();
	void handleClient(int fd);
	[[nodiscard]] bool parseRequest(const std::string& raw, HttpRequest& request, int& error_status) const;
	void writeResponse(int fd, const HttpResponse& response) const;

	std::string host_;
	std::uint16_t requested_port_{0};
	std::uint16_t bound_port_{0};
	HttpHandler handler_;
	std::atomic<bool> stop_requested_{false};
	std::atomic<bool> running_{false};
	std::thread thread_;
	int listen_fd_{-1};
};

} // namespace catena::api
