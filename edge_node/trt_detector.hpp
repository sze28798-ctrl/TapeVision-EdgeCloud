#pragma once

#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "domain.hpp"

class TensorRTDefectDetector {
public:
    TensorRTDefectDetector(const std::string& engine_path,
                           float defect_threshold,
                           int defect_class_id);
    ~TensorRTDefectDetector();

    TensorRTDefectDetector(const TensorRTDefectDetector&) = delete;
    TensorRTDefectDetector& operator=(const TensorRTDefectDetector&) = delete;
    TensorRTDefectDetector(TensorRTDefectDetector&&) = delete;
    TensorRTDefectDetector& operator=(TensorRTDefectDetector&&) = delete;

    bool ready() const;
    std::vector<DetectionBox> infer(cv::Mat& frame);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
