#include "defect_filter.hpp"

DefectDecision decide_defect(const std::vector<DetectionBox>& detections,
                             float threshold,
                             int required_class_id) {
    DefectDecision decision;
    for (std::size_t i = 0; i < detections.size(); ++i) {
        const DetectionBox& detection = detections[i];
        if (!(detection.confidence > threshold)) {
            continue;
        }
        if (required_class_id >= 0 && detection.class_id != required_class_id) {
            continue;
        }

        decision.accepted_detections.push_back(detection);
        if (!decision.has_defect || detection.confidence > decision.best_confidence) {
            decision.has_defect = true;
            decision.best_class_id = detection.class_id;
            decision.best_confidence = detection.confidence;
        }
    }
    return decision;
}
