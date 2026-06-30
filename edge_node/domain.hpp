#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

enum class FrameState {
    Normal,
    HasDefect
};

struct DetectionBox {
    DetectionBox()
        : class_id(-1),
          confidence(0.0f),
          box() {}

    DetectionBox(int class_id_value, float confidence_value, const cv::Rect& box_value)
        : class_id(class_id_value),
          confidence(confidence_value),
          box(box_value) {}

    int class_id;
    float confidence;
    cv::Rect box;
};

struct DefectDecision {
    DefectDecision()
        : has_defect(false),
          best_class_id(-1),
          best_confidence(0.0f) {}

    bool has_defect;
    int best_class_id;
    float best_confidence;
    std::vector<DetectionBox> accepted_detections;
};
