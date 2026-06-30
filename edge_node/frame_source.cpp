#include "frame_source.hpp"

VideoFrameSource::VideoFrameSource(const std::string& video_path, bool loop_video)
    : video_path_(video_path),
      loop_video_(loop_video),
      capture_(),
      open_attempted_(false) {}

bool VideoFrameSource::ensure_open(std::string* error) {
    if (capture_.isOpened()) {
        return true;
    }
    if (!open_attempted_) {
        open_attempted_ = true;
        capture_.open(video_path_);
    }
    if (!capture_.isOpened()) {
        if (error) {
            *error = "failed to open video: " + video_path_;
        }
        return false;
    }
    return true;
}

FrameReadResult VideoFrameSource::read_next(cv::Mat& output, std::string* error) {
    if (!ensure_open(error)) {
        return FrameReadResult::OpenFailed;
    }

    if (capture_.read(output) && !output.empty()) {
        return FrameReadResult::Frame;
    }

    if (!loop_video_) {
        return FrameReadResult::EndOfStream;
    }

    const bool rewound = capture_.set(cv::CAP_PROP_POS_FRAMES, 0);
    const bool rewind_read = capture_.read(output);
    if (rewind_read && !output.empty()) {
        return FrameReadResult::Frame;
    }
    if (!rewound || !rewind_read || output.empty()) {
        capture_.release();
        capture_.open(video_path_);
        if (capture_.read(output) && !output.empty()) {
            return FrameReadResult::Frame;
        }
    }
    if (error) {
        *error = "failed to decode frame after rewind: " + video_path_;
    }
    return FrameReadResult::DecodeFailed;
}
