#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

struct PendingDefectEvent {
    PendingDefectEvent()
        : frame_id(0),
          confidence(0.0f),
          class_id(-1) {}

    uint64_t frame_id;
    float confidence;
    int class_id;
    std::string object_name;
    std::string image_path;
    std::string meta_path;
};

class PendingDefectStore {
public:
    explicit PendingDefectStore(const std::string& pending_spool_path);

    bool enqueue_failed_storage(uint64_t frame_id,
                                float confidence,
                                int class_id,
                                const std::string& object_name,
                                const cv::Mat& image,
                                std::string* error);

    std::vector<PendingDefectEvent> load_pending(std::size_t max_events) const;
    bool mark_recovered(const PendingDefectEvent& event, std::string* error) const;

    std::string root_dir() const;

private:
    std::string root_dir_;
    std::string image_dir_;
    std::string meta_dir_;

    bool ensure_directories(std::string* error) const;
};
