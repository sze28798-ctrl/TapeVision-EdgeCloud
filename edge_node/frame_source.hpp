#pragma once

#include <string>

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

enum class FrameReadResult {
    Frame,
    EndOfStream,
    OpenFailed,
    DecodeFailed
};

class VideoFrameSource {
public:
    VideoFrameSource(const std::string& video_path, bool loop_video);

    FrameReadResult read_next(cv::Mat& output, std::string* error);

private:
    std::string video_path_;
    bool loop_video_;
    cv::VideoCapture capture_;
    bool open_attempted_;

    bool ensure_open(std::string* error);
};
