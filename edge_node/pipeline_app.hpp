#pragma once

#include <atomic>

#include "app_config.hpp"

class PipelineApp {
public:
    PipelineApp(const AppConfig& config, std::atomic<bool>& running);

    int run();

private:
    AppConfig config_;
    std::atomic<bool>& running_;
};
