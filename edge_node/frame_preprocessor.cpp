#include "frame_preprocessor.hpp"

#include <opencv2/imgproc.hpp>

bool normalize_frame(cv::Mat& frame,
                     int target_width,
                     int target_height,
                     std::string* error) {
    if (frame.empty()) {
        if (error) {
            *error = "cannot normalize empty frame";
        }
        return false;
    }
    if (target_width <= 0 || target_height <= 0) {
        if (error) {
            *error = "target frame size must be positive";
        }
        return false;
    }

    if (frame.depth() != CV_8U) {
        if (error) {
            *error = "frame depth must be 8-bit";
        }
        return false;
    }

    if (frame.channels() == 1) {
        cv::cvtColor(frame, frame, cv::COLOR_GRAY2BGR);
    } else if (frame.channels() == 4) {
        cv::cvtColor(frame, frame, cv::COLOR_BGRA2BGR);
    } else if (frame.channels() != 3) {
        if (error) {
            *error = "unsupported frame channel count";
        }
        return false;
    }

    if (frame.cols != target_width || frame.rows != target_height || frame.type() != CV_8UC3) {
        cv::resize(frame, frame, cv::Size(target_width, target_height));
    }
    return true;
}
