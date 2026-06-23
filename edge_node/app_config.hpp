#pragma once

#include <string>

extern const char* const kVideoPath;
extern const char* const kYoloV8EnginePath;
extern const char* const kLakePath;
extern const char* const kSeaweedMasterHost;
extern const int kSeaweedMasterPort;
extern const bool kLoopVideoInput;

struct AppConfig {
    std::string video_path;
    std::string engine_path;
    std::string lake_path;
    std::string seaweed_master_host;
    int seaweed_master_port;
    bool loop_video_input;
};

AppConfig load_config();
void log_config(const AppConfig& config);
