#include "app_config.hpp"

#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>

const char* const kVideoPath =
    "/home/WD24301037/TapeVision-EdgeCloud/edge_node/tensorrtx/assets/test_factory.mp4";
const char* const kYoloV8EnginePath =
    "/home/WD24301037/TapeVision-EdgeCloud/edge_node/tensorrtx/yolov8/build/yolov8n.engine";
const char* const kPendingSpoolPath = "/home/WD24301037/TapeVision-EdgeCloud/central_cloud/pending_spool";
const char* const kMinioObjectRoot = "/home/WD24301037/TapeVision-EdgeCloud/central_cloud/minio_objects";
const char* const kMinioBucket = "tapevision-evidence";
const char* const kMySqlEventLogPath = "/home/WD24301037/TapeVision-EdgeCloud/central_cloud/mysql/defect_events.sql";
const char* const kRedisEventLogPath = "/home/WD24301037/TapeVision-EdgeCloud/central_cloud/redis/defect_events.stream";
const char* const kMinioEndpoint = "";
const char* const kMinioAccessKey = "";
const char* const kMinioSecretKey = "";
const char* const kMySqlDsn = "";
const char* const kRedisUrl = "";
const bool kLoopVideoInput = false;
const float kDefectThreshold = 0.80f;
const int kDefectClassId = -1;
const int kFrameWidth = 1920;
const int kFrameHeight = 1080;
const int kFrameFps = 30;
const std::size_t kFramePoolCapacity = 16;
const std::size_t kInferQueueCapacity = 4;
const std::size_t kStorageQueueCapacity = 8;

namespace {

std::string env_or_default(const char* name, const char* default_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }
    return value;
}

int env_int_or_default(const char* name, int default_value, int min_value, int max_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    errno = 0;
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < min_value || parsed > max_value) {
        std::cerr << "[Config] invalid integer for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return static_cast<int>(parsed);
}

std::size_t env_size_or_default(const char* name,
                                std::size_t default_value,
                                std::size_t min_value,
                                std::size_t max_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    errno = 0;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < min_value || parsed > max_value) {
        std::cerr << "[Config] invalid size for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return static_cast<std::size_t>(parsed);
}

float env_float_or_default(const char* name, float default_value, float min_value, float max_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    errno = 0;
    char* end = nullptr;
    const float parsed = std::strtof(value, &end);
    if (errno != 0 || end == value || *end != '\0' || !std::isfinite(parsed) || parsed < min_value ||
        parsed > max_value) {
        std::cerr << "[Config] invalid float for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return parsed;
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
    config.pending_spool_path = env_or_default("TV_PENDING_SPOOL_PATH", kPendingSpoolPath);
    config.minio_object_root = env_or_default("TV_MINIO_OBJECT_ROOT", kMinioObjectRoot);
    config.minio_bucket = env_or_default("TV_MINIO_BUCKET", kMinioBucket);
    config.mysql_event_log_path = env_or_default("TV_MYSQL_EVENT_LOG_PATH", kMySqlEventLogPath);
    config.redis_event_log_path = env_or_default("TV_REDIS_EVENT_LOG_PATH", kRedisEventLogPath);
    config.minio_endpoint = env_or_default("MINIO_ENDPOINT", kMinioEndpoint);
    config.minio_access_key = env_or_default("MINIO_ACCESS_KEY", kMinioAccessKey);
    config.minio_secret_key = env_or_default("MINIO_SECRET_KEY", kMinioSecretKey);
    config.mysql_dsn = env_or_default("MYSQL_DSN", kMySqlDsn);
    config.redis_url = env_or_default("REDIS_URL", kRedisUrl);
    config.loop_video_input = env_bool_or_default("TV_LOOP_VIDEO", kLoopVideoInput);
    config.defect_threshold = env_float_or_default("TV_DEFECT_THRESHOLD", kDefectThreshold, 0.0f, 1.0f);
    config.defect_class_id = env_int_or_default("TV_DEFECT_CLASS_ID", kDefectClassId, -1, 10000);
    config.frame_width = env_int_or_default("TV_FRAME_WIDTH", kFrameWidth, 1, 16384);
    config.frame_height = env_int_or_default("TV_FRAME_HEIGHT", kFrameHeight, 1, 16384);
    config.frame_fps = env_int_or_default("TV_FRAME_FPS", kFrameFps, 1, 240);
    config.frame_pool_capacity =
        env_size_or_default("TV_FRAME_POOL_CAPACITY", kFramePoolCapacity, 1, 1024);
    config.infer_queue_capacity =
        env_size_or_default("TV_INFER_QUEUE_CAPACITY", kInferQueueCapacity, 1, 1024);
    config.storage_queue_capacity =
        env_size_or_default("TV_STORAGE_QUEUE_CAPACITY", kStorageQueueCapacity, 1, 1024);
    return config;
}

void log_config(const AppConfig& config) {
    std::cerr << "[Config] video_path=" << config.video_path << std::endl;
    std::cerr << "[Config] engine_path=" << config.engine_path << std::endl;
    std::cerr << "[Config] pending_spool_path=" << config.pending_spool_path << std::endl;
    std::cerr << "[Config] minio_object_root=" << config.minio_object_root << std::endl;
    std::cerr << "[Config] minio_bucket=" << config.minio_bucket << std::endl;
    std::cerr << "[Config] mysql_event_log_path=" << config.mysql_event_log_path << std::endl;
    std::cerr << "[Config] redis_event_log_path=" << config.redis_event_log_path << std::endl;
    std::cerr << "[Config] minio_endpoint=" << config.minio_endpoint << std::endl;
    std::cerr << "[Config] minio_access_key=" << (config.minio_access_key.empty() ? "<empty>" : "<set>") << std::endl;
    std::cerr << "[Config] minio_secret_key=" << (config.minio_secret_key.empty() ? "<empty>" : "<set>") << std::endl;
    std::cerr << "[Config] mysql_dsn=" << config.mysql_dsn << std::endl;
    std::cerr << "[Config] redis_url=" << config.redis_url << std::endl;
    std::cerr << "[Config] loop_video_input=" << (config.loop_video_input ? "true" : "false") << std::endl;
    std::cerr << "[Config] defect_threshold=" << config.defect_threshold << std::endl;
    std::cerr << "[Config] defect_class_id=" << config.defect_class_id << std::endl;
    std::cerr << "[Config] frame_size=" << config.frame_width << "x" << config.frame_height << std::endl;
    std::cerr << "[Config] frame_fps=" << config.frame_fps << std::endl;
    std::cerr << "[Config] frame_pool_capacity=" << config.frame_pool_capacity << std::endl;
    std::cerr << "[Config] infer_queue_capacity=" << config.infer_queue_capacity << std::endl;
    std::cerr << "[Config] storage_queue_capacity=" << config.storage_queue_capacity << std::endl;
}
