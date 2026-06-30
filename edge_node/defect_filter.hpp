#pragma once

#include <vector>

#include "domain.hpp"

DefectDecision decide_defect(const std::vector<DetectionBox>& detections,
                             float threshold,
                             int required_class_id);
