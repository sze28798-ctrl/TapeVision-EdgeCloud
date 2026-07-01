#include <atomic>
#include <csignal>

#include "app_config.hpp"
#include "pipeline_app.hpp"

namespace {

std::atomic<bool> g_running(true);

void handle_signal(int) {
    g_running.store(false, std::memory_order_release);
}

}  // namespace

int main() {
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    const AppConfig config = load_config();
    log_config(config);

    PipelineApp app(config, g_running);
    return app.run();
}
