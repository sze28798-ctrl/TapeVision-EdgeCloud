#pragma once

#include <cstdint>
#include <string>

#include <opencv2/core.hpp>

struct EvidenceWriteResult {
    EvidenceWriteResult()
        : ok(false) {}

    bool ok;
    std::string image_ref;
    std::string image_path;
    std::string object_key;
};

class MinioEvidenceStore {
public:
    MinioEvidenceStore(const std::string& object_root,
                       const std::string& bucket,
                       const std::string& endpoint = std::string(),
                       const std::string& access_key = std::string(),
                       const std::string& secret_key = std::string());

    EvidenceWriteResult write_evidence_image(const std::string& object_name,
                                             const cv::Mat& image,
                                             std::string* error) const;

private:
    std::string object_root_;
    std::string bucket_;
    std::string endpoint_;
    std::string access_key_;
    std::string secret_key_;
};

class MySqlEventStore {
public:
    explicit MySqlEventStore(const std::string& event_log_path,
                             const std::string& dsn = std::string());

    bool write_defect_event(uint64_t frame_id,
                            float confidence,
                            int class_id,
                            const std::string& image_ref,
                            const std::string& object_name,
                            std::string* error) const;

private:
    std::string event_log_path_;
    std::string dsn_;
};

class RedisEventQueue {
public:
    explicit RedisEventQueue(const std::string& event_log_path,
                             const std::string& redis_url = std::string());

    bool publish_storage_event(uint64_t frame_id,
                               int class_id,
                               const std::string& object_name,
                               const std::string& image_ref,
                               std::string* error) const;

private:
    std::string event_log_path_;
    std::string redis_url_;
};
