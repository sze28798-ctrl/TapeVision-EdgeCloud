#pragma once

#include <string>

#include <opencv2/core.hpp>

bool normalize_frame(cv::Mat& frame,
                     int target_width,
                     int target_height,
                     std::string* error);
