#include "http_server.h"

#include <cerrno>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

bool is_invalid(socket_type value) {
#ifdef _WIN32
    return value == INVALID_SOCKET;
#else
    return value < 0;
#endif
}

std::string now_http_date() {
    using namespace std::chrono;
    auto now = system_clock::now();
    auto time = system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &time);
#else
    gmtime_r(&time, &tm);
#endif
    char buffer[64]{};
    std::strftime(buffer, sizeof(buffer), "%a, %d %b %Y %H:%M:%S GMT", &tm);
    return buffer;
}

std::string guess_mime_type(const std::filesystem::path& path) {
    const auto ext = path.extension().string();
    if (ext == ".html" || ext == ".htm") return "text/html";
    if (ext == ".css") return "text/css";
    if (ext == ".js") return "application/javascript";
    if (ext == ".json") return "application/json";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".txt") return "text/plain";
    return "application/octet-stream";
}

std::string normalize_path(std::string_view target) {
    const auto query_pos = target.find('?');
    if (query_pos != std::string_view::npos) {
        target = target.substr(0, query_pos);
    }

    if (target.empty() || target == "/") {
        return "index.html";
    }

    std::filesystem::path path{target};
    std::filesystem::path normalized;

    for (const auto& part : path) {
        if (part == "..") {
            continue;
        }
        if (part == ".") {
            continue;
        }
        normalized /= part;
    }

    if (normalized.has_root_path()) {
        normalized = normalized.relative_path();
    }

    if (normalized.empty()) {
        return "index.html";
    }

    return normalized.generic_string();
}
} // namespace

HttpServer::HttpServer(ServerConfig config)
    : config_(std::move(config)),
      thread_pool_(config_.worker_threads == 0 ? std::thread::hardware_concurrency() : config_.worker_threads) {
    if (config_.worker_threads == 0) {
        config_.worker_threads = std::thread::hardware_concurrency();
    }
    if (config_.worker_threads == 0) {
        config_.worker_threads = 1;
    }

    if (!std::filesystem::exists(config_.document_root)) {
        throw std::runtime_error("Document root does not exist: " + config_.document_root.string());
    }

    canonical_root_ = std::filesystem::canonical(config_.document_root);
    config_.document_root = canonical_root_;
}

HttpServer::~HttpServer() {
    stop();
}

void HttpServer::start() {
    if (running_) {
        throw std::runtime_error("Server already running");
    }

    initialize_network_stack();
    create_listen_socket();

    running_.store(true);
    std::cout << "HTTP server listening on " << config_.host << ":" << config_.port << "\n";
    server_loop();
}

void HttpServer::stop() {
    if (!running_) {
        return;
    }

    running_.store(false);

    if (!is_invalid(listen_socket_)) {
        CLOSE_SOCKET(listen_socket_);
        listen_socket_ = invalid_socket;
    }

    thread_pool_.shutdown();
    cleanup_network_stack();
}

void HttpServer::initialize_network_stack() {
#ifdef _WIN32
    WSADATA wsaData;
    if (const auto result = WSAStartup(MAKEWORD(2, 2), &wsaData); result != 0) {
        throw std::runtime_error("WSAStartup failed with error: " + std::to_string(result));
    }
    winsock_initialized_ = true;
#endif
}

void HttpServer::cleanup_network_stack() {
#ifdef _WIN32
    if (winsock_initialized_) {
        WSACleanup();
        winsock_initialized_ = false;
    }
#endif
}

void HttpServer::create_listen_socket() {
    listen_socket_ = static_cast<socket_type>(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (is_invalid(listen_socket_)) {
        throw std::runtime_error("Failed to create socket");
    }

    int enable = 1;
    setsockopt(listen_socket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&enable), sizeof(enable));

    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(config_.port);
    if (config_.host == "0.0.0.0") {
        server_addr.sin_addr.s_addr = INADDR_ANY;
    } else {
        if (::inet_pton(AF_INET, config_.host.c_str(), &server_addr.sin_addr) <= 0) {
            throw std::runtime_error("Invalid host address: " + config_.host);
        }
    }

    if (::bind(listen_socket_, reinterpret_cast<sockaddr*>(&server_addr), sizeof(server_addr)) == kSocketError) {
        throw std::runtime_error("Bind failed");
    }

    if (::listen(listen_socket_, config_.backlog) == kSocketError) {
        throw std::runtime_error("Listen failed");
    }
}

void HttpServer::server_loop() {
    while (running_) {
        sockaddr_in client_addr{};
#ifdef _WIN32
        int client_len = static_cast<int>(sizeof(client_addr));
#else
        socklen_t client_len = sizeof(client_addr);
#endif
        auto client_socket = accept(listen_socket_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);

        if (is_invalid(client_socket)) {
#ifdef _WIN32
            const auto err = WSAGetLastError();
            if (err == WSAEINTR) {
                continue;
            }
#else
            if (errno == EINTR) {
                continue;
            }
#endif
            if (running_) {
                std::cerr << "Accept failed\n";
            }
            continue;
        }

        thread_pool_.enqueue([this, client_socket]() { handle_client(client_socket); });
    }
}

void HttpServer::handle_client(socket_type client_socket) {
    constexpr std::size_t buffer_size = 4096;
    std::string request_buffer;
    request_buffer.reserve(buffer_size);
    char buffer[buffer_size];

    while (true) {
        const int bytes_received = recv(client_socket, buffer, static_cast<int>(buffer_size), 0);
        if (bytes_received <= 0) {
            break;
        }
        request_buffer.append(buffer, bytes_received);
        if (request_buffer.find("\r\n\r\n") != std::string::npos) {
            break;
        }
    }

    if (request_buffer.empty()) {
        CLOSE_SOCKET(client_socket);
        return;
    }

    auto request = parse_request(request_buffer);
    std::string response;

    if (!request) {
        response = build_error_response(400, "Bad Request");
    } else {
        response = build_response(*request);
    }

    send(client_socket, response.c_str(), static_cast<int>(response.size()), 0);
    CLOSE_SOCKET(client_socket);
}

std::optional<HttpRequest> HttpServer::parse_request(const std::string& raw_request) const {
    std::istringstream stream(raw_request);
    std::string request_line;
    if (!std::getline(stream, request_line)) {
        return std::nullopt;
    }

    if (!request_line.empty() && request_line.back() == '\r') {
        request_line.pop_back();
    }

    std::istringstream line_stream(request_line);
    HttpRequest request;
    if (!(line_stream >> request.method >> request.target >> request.version)) {
        return std::nullopt;
    }

    return request;
}

std::string HttpServer::build_response(const HttpRequest& request) const {
    if (request.method != "GET") {
        return build_error_response(405, "Method Not Allowed");
    }

    const auto normalized = normalize_path(request.target);
    const auto candidate = (canonical_root_ / normalized).lexically_normal();

    const auto root_str = canonical_root_.generic_string();
    const auto candidate_str = candidate.generic_string();

    if (candidate_str.rfind(root_str, 0) != 0) {
        return build_error_response(403, "Forbidden");
    }

    if (!std::filesystem::exists(candidate) || !std::filesystem::is_regular_file(candidate)) {
        return build_error_response(404, "Not Found");
    }

    std::ifstream file(candidate, std::ios::binary);
    std::ostringstream body_stream;
    body_stream << file.rdbuf();
    const auto body = body_stream.str();

    std::ostringstream response;
    response << "HTTP/1.1 200 OK\r\n";
    response << "Date: " << now_http_date() << "\r\n";
    response << "Server: MinimalCppServer/0.1\r\n";
    response << "Content-Type: " << guess_mime_type(candidate) << "\r\n";
    response << "Content-Length: " << body.size() << "\r\n";
    response << "Connection: close\r\n\r\n";
    response << body;

    return response.str();
}

std::string HttpServer::build_error_response(int status, std::string_view message) const {
    std::ostringstream body;
    body << "<html><head><title>" << status << " " << message << "</title></head>";
    body << "<body><h1>" << status << " " << message << "</h1>";
    body << "<p>The request could not be processed.</p></body></html>";

    const auto body_str = body.str();

    std::ostringstream response;
    response << "HTTP/1.1 " << status << " " << message << "\r\n";
    response << "Date: " << now_http_date() << "\r\n";
    response << "Server: MinimalCppServer/0.1\r\n";
    response << "Content-Type: text/html\r\n";
    response << "Content-Length: " << body_str.size() << "\r\n";
    response << "Connection: close\r\n\r\n";
    response << body_str;

    return response.str();
}

