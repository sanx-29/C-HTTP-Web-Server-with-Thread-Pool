#include "http_server.h"

#include <filesystem>
#include <iostream>

int main(int argc, char* argv[]) {
    try {
        ServerConfig config;
        if (argc > 1) {
            config.port = static_cast<uint16_t>(std::stoi(argv[1]));
        }

        if (argc > 2) {
            config.document_root = std::filesystem::path(argv[2]);
        } else {
            config.document_root = std::filesystem::current_path() / "www";
        }

        if (!std::filesystem::exists(config.document_root)) {
            std::filesystem::create_directories(config.document_root);
        }

        HttpServer server(config);
        server.start();
    } catch (const std::exception& ex) {
        std::cerr << "Fatal error: " << ex.what() << "\n";
        return 1;
    }

    return 0;
}

