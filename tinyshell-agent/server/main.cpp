#include "Server.h"
#include "../config/tsh_config.h"
#include <iostream>
#include <stdexcept>

int main(int argc, char **argv) {
    try {
        const auto cfg = tsh::Config::load_from_env();
        cfg.require_server_secrets();

        std::cout << "[TinyShell] Starting server on port " << cfg.server_port << "\n" << std::flush;
        Server s(cfg.server_port);
        if (argc > 0 && argv != nullptr && argv[0] != nullptr)
            s.set_executable_path(argv[0]);
        s.run();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[TinyShell] Startup failed: " << e.what() << "\n\n"
                  << "Set the required API token before starting the server.\n"
                  << "Example:\n"
                  << "  sudo env TSH_API_TOKEN='change-me-api-token' ./tsh_server\n";
        return 1;
    }
}
