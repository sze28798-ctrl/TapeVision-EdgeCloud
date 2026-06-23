#include "app_config.hpp"

#include <cstdlib>
#include <iostream>

const char* const kVideoPath =
    "/home/WD24301037/TapeVision-EdgeCloud/edge_node/tensorrtx/assets/test_factory.mp4";
const char* const kYoloV8EnginePath =
    "/home/WD24301037/TapeVision-EdgeCloud/edge_node/tensorrtx/yolov8/build/yolov8n.engine";
const char* const kLakePath = "/home/WD24301037/TapeVision-EdgeCloud/central_cloud/mount_point";
const char* const kSeaweedMasterHost = "127.0.0.1";
const int kSeaweedMasterPort = 9333;
const bool kLoopVideoInput = false;

namespace {

std::string env_or_default(const char* name, const char* default_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }
    return value;
}

int env_int_or_default(const char* name, int default_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (end == value || *end != '\0') {
        std::cerr << "[Config] invalid integer for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return static_cast<int>(parsed);
}

bool env_bool_or_default(const char* name, bool default_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    const std::string text(value);
    if (text == "1" || text == "true" || text == "TRUE" || text == "yes" || text == "YES" ||
        text == "on" || text == "ON") {
        return true;
    }
    if (text == "0" || text == "false" || text == "FALSE" || text == "no" || text == "NO" ||
        text == "off" || text == "OFF") {
        return false;
    }

    std::cerr << "[Config] invalid boolean for " << name << ": " << text
              << ", using " << (default_value ? "true" : "false") << std::endl;
    return default_value;
}

}  // namespace

AppConfig load_config() {
    AppConfig config;
    config.video_path = env_or_default("TV_VIDEO_PATH", kVideoPath);
    config.engine_path = env_or_default("TV_ENGINE_PATH", kYoloV8EnginePath);
    config.lake_path = env_or_default("TV_LAKE_PATH", kLakePath);
    config.seaweed_master_host = env_or_default("TV_SEAWEED_MASTER_HOST", kSeaweedMasterHost);
    config.seaweed_master_port = env_int_or_default("TV_SEAWEED_MASTER_PORT", kSeaweedMasterPort);
    config.loop_video_input = env_bool_or_default("TV_LOOP_VIDEO", kLoopVideoInput);
    return config;
}

void log_config(const AppConfig& config) {
    std::cerr << "[Config] video_path=" << config.video_path << std::endl;
    std::cerr << "[Config] engine_path=" << config.engine_path << std::endl;
    std::cerr << "[Config] lake_path=" << config.lake_path << std::endl;
    std::cerr << "[Config] seaweed_master=" << config.seaweed_master_host << ":"
              << config.seaweed_master_port << std::endl;
    std::cerr << "[Config] loop_video_input=" << (config.loop_video_input ? "true" : "false") << std::endl;
}
