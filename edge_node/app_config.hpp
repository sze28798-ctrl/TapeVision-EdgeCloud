#pragma once

#include <cstddef>
#include <string>

extern const char* const kVideoPath;
extern const char* const kYoloV8EnginePath;
extern const char* const kLakePath;
extern const char* const kSeaweedMasterHost;
extern const int kSeaweedMasterPort;
extern const bool kLoopVideoInput;
extern const float kDefectThreshold;
extern const int kDefectClassId;
extern const int kFrameWidth;
extern const int kFrameHeight;
extern const int kFrameFps;
extern const std::size_t kFramePoolCapacity;
extern const std::size_t kInferQueueCapacity;
extern const std::size_t kStorageQueueCapacity;

struct AppConfig {
    std::string video_path;
    std::string engine_path;
    std::string lake_path;
    std::string seaweed_master_host;
    int seaweed_master_port;
    bool loop_video_input;
    float defect_threshold;
    int defect_class_id;
    int frame_width;
    int frame_height;
    int frame_fps;
    std::size_t frame_pool_capacity;
    std::size_t infer_queue_capacity;
    std::size_t storage_queue_capacity;
};

AppConfig load_config();
void log_config(const AppConfig& config);
