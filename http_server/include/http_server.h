#pragma once

#include "thread_pool.h"

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#    include <winsock2.h>
#    include <ws2tcpip.h>
using socket_type = SOCKET;
inline constexpr socket_type invalid_socket = INVALID_SOCKET;
#    define CLOSE_SOCKET closesocket
#else
#    include <arpa/inet.h>
#    include <netinet/in.h>
#    include <sys/socket.h>
#    include <unistd.h>
using socket_type = int;
inline constexpr socket_type invalid_socket = -1;
#    define CLOSE_SOCKET ::close
#endif

struct ServerConfig {
    std::string host{"0.0.0.0"};
    uint16_t port{8080};
    std::filesystem::path document_root{"."};
    int backlog{64};
    std::size_t worker_threads{std::thread::hardware_concurrency()};
};

struct HttpRequest {
    std::string method;
    std::string target;
    std::string version;
};

class HttpServer {
public:
    explicit HttpServer(ServerConfig config);
    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    void start();
    void stop();

private:
    void initialize_network_stack();
    void cleanup_network_stack();
    void create_listen_socket();
    void server_loop();
    void handle_client(socket_type client_socket);
    std::optional<HttpRequest> parse_request(const std::string& raw_request) const;
    std::string build_response(const HttpRequest& request) const;
    std::string build_error_response(int status, std::string_view message) const;

    ServerConfig config_;
    ThreadPool thread_pool_;
    std::filesystem::path canonical_root_;
    socket_type listen_socket_{invalid_socket};
    std::atomic<bool> running_{false};
#ifdef _WIN32
    bool winsock_initialized_{false};
#endif
};

