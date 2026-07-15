#pragma once

#include <cstddef>
#include <string>

extern const char* const kVideoPath;
extern const char* const kYoloV8EnginePath;
extern const char* const kPendingSpoolPath;
extern const char* const kMinioObjectRoot;
extern const char* const kMinioBucket;
extern const char* const kMySqlEventLogPath;
extern const char* const kRedisEventLogPath;
extern const char* const kMinioEndpoint;
extern const char* const kMinioAccessKey;
extern const char* const kMinioSecretKey;
extern const char* const kMySqlDsn;
extern const char* const kRedisUrl;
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
    std::string pending_spool_path;
    std::string minio_object_root;
    std::string minio_bucket;
    std::string mysql_event_log_path;
    std::string redis_event_log_path;
    std::string minio_endpoint;
    std::string minio_access_key;
    std::string minio_secret_key;
    std::string mysql_dsn;
    std::string redis_url;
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
