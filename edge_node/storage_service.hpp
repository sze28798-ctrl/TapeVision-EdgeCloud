#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "domain.hpp"
#include "pending_defect_store.hpp"
#include "storage_backends.hpp"

struct StorageConfig {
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
};

struct StorageRequest {
    StorageRequest()
        : frame_id(0),
          confidence(0.0f),
          class_id(-1) {}

    uint64_t frame_id;
    float confidence;
    int class_id;
    std::string object_name;
    cv::Mat evidence;
    std::vector<DetectionBox> detections;
};

struct StorageResult {
    StorageResult()
        : ok(false),
          pending_saved(false) {}

    bool ok;
    bool pending_saved;
    std::string image_ref;
    std::string error;
};

struct PendingRecoveryResult {
    PendingRecoveryResult()
        : attempted(0),
          recovered(0),
          still_pending(0) {}

    std::size_t attempted;
    std::size_t recovered;
    std::size_t still_pending;
};

class StorageService {
public:
    explicit StorageService(const StorageConfig& config);

    StorageResult store_defect(const StorageRequest& request);
    PendingRecoveryResult retry_pending(std::size_t max_events);
    std::size_t pending_count(std::size_t max_events) const;

private:
    StorageConfig config_;
    PendingDefectStore pending_store_;
    MinioEvidenceStore minio_store_;
    MySqlEventStore event_store_;
    RedisEventQueue redis_events_;
};
