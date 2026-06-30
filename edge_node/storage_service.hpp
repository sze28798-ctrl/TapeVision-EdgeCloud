#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "domain.hpp"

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
    explicit StorageService(const std::string& lake_path);

    StorageResult store_defect(const StorageRequest& request);
    PendingRecoveryResult retry_pending(std::size_t max_events);
    std::size_t pending_count(std::size_t max_events) const;

private:
    std::string lake_path_;
};
