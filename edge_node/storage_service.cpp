#include "storage_service.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "evidence_store.hpp"
#include "event_logger.hpp"
#include "pending_defect_store.hpp"

namespace {

int best_class_id(const std::vector<DetectionBox>& detections, int fallback_class_id) {
    int class_id = fallback_class_id;
    float confidence = -1.0f;
    for (std::size_t i = 0; i < detections.size(); ++i) {
        if (detections[i].confidence > confidence) {
            confidence = detections[i].confidence;
            class_id = detections[i].class_id;
        }
    }
    return class_id;
}

void draw_evidence_overlay(cv::Mat& image, const std::vector<DetectionBox>& detections) {
    if (image.empty()) {
        return;
    }

    const cv::Rect image_bounds(0, 0, image.cols, image.rows);
    for (std::size_t i = 0; i < detections.size(); ++i) {
        const DetectionBox& detection = detections[i];
        const cv::Rect box = detection.box & image_bounds;
        if (box.empty()) {
            continue;
        }

        cv::rectangle(image, box, cv::Scalar(0, 0, 255), 2);

        std::ostringstream label;
        label << "class " << detection.class_id << " "
              << std::fixed << std::setprecision(2) << detection.confidence;
        int baseline = 0;
        const cv::Size label_size =
            cv::getTextSize(label.str(), cv::FONT_HERSHEY_SIMPLEX, 0.6, 1, &baseline);
        const int top = std::max(box.y, label_size.height + baseline + 4);
        const cv::Rect label_bg(box.x,
                                top - label_size.height - baseline - 4,
                                std::min(label_size.width + 8, image.cols - box.x),
                                label_size.height + baseline + 4);
        cv::rectangle(image, label_bg, cv::Scalar(0, 0, 255), cv::FILLED);
        cv::putText(image,
                    label.str(),
                    cv::Point(box.x + 4, top - baseline - 2),
                    cv::FONT_HERSHEY_SIMPLEX,
                    0.6,
                    cv::Scalar(255, 255, 255),
                    1);
    }
}

bool save_pending(PendingDefectStore& pending_store,
                  const StorageRequest& request,
                  const cv::Mat& evidence,
                  std::string* error) {
    const int class_id = best_class_id(request.detections, request.class_id);
    return pending_store.enqueue_failed_storage(request.frame_id,
                                                request.confidence,
                                                class_id,
                                                request.object_name,
                                                evidence,
                                                error);
}

}  // namespace

StorageService::StorageService(const std::string& lake_path)
    : lake_path_(lake_path) {}

StorageResult StorageService::store_defect(const StorageRequest& request) {
    StorageResult result;
    if (request.evidence.empty()) {
        result.error = "storage request has empty evidence image";
        return result;
    }

    cv::Mat evidence = request.evidence.clone();
    draw_evidence_overlay(evidence, request.detections);

    EvidenceStore evidence_store(lake_path_);
    std::string error;
    const EvidenceWriteResult stored =
        evidence_store.write_evidence_image(request.object_name, evidence, &error);
    if (!stored.ok) {
        result.error = "evidence write failed: " + error;
        PendingDefectStore pending_store(lake_path_);
        result.pending_saved = save_pending(pending_store, request, evidence, &error);
        if (!result.pending_saved && !error.empty()) {
            result.error += "; pending save failed: " + error;
        }
        return result;
    }

    const int class_id = best_class_id(request.detections, request.class_id);
    if (!write_defect_log(request.frame_id,
                          request.confidence,
                          class_id,
                          stored.image_ref,
                          request.object_name,
                          lake_path_)) {
        result.error = "event log write failed";
        PendingDefectStore pending_store(lake_path_);
        result.pending_saved = save_pending(pending_store, request, evidence, &error);
        if (!result.pending_saved && !error.empty()) {
            result.error += "; pending save failed: " + error;
        }
        return result;
    }

    result.ok = true;
    result.image_ref = stored.image_ref;
    return result;
}

PendingRecoveryResult StorageService::retry_pending(std::size_t max_events) {
    PendingRecoveryResult result;
    PendingDefectStore pending_store(lake_path_);
    EvidenceStore evidence_store(lake_path_);

    const std::vector<PendingDefectEvent> pending = pending_store.load_pending(max_events);
    result.attempted = pending.size();
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const PendingDefectEvent& event = pending[i];
        cv::Mat image = cv::imread(event.image_path, cv::IMREAD_COLOR);
        if (image.empty()) {
            ++result.still_pending;
            continue;
        }

        std::string error;
        const EvidenceWriteResult stored =
            evidence_store.write_evidence_image(event.object_name, image, &error);
        if (!stored.ok) {
            ++result.still_pending;
            continue;
        }

        if (!write_defect_log(event.frame_id,
                              event.confidence,
                              event.class_id,
                              stored.image_ref,
                              event.object_name,
                              lake_path_)) {
            ++result.still_pending;
            continue;
        }

        if (!pending_store.mark_recovered(event, &error)) {
            ++result.still_pending;
            continue;
        }
        ++result.recovered;
    }
    return result;
}

std::size_t StorageService::pending_count(std::size_t max_events) const {
    PendingDefectStore pending_store(lake_path_);
    return pending_store.load_pending(max_events).size();
}
