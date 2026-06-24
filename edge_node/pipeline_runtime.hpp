#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <queue>
#include <utility>

inline bool passes_defect_threshold(float confidence, float threshold) {
    return confidence > threshold;
}

enum class FrameConfigError {
    None,
    PixelLimitExceeded,
    PoolBudgetExceeded
};

struct FrameConfigValidation {
    FrameConfigValidation(FrameConfigError validation_error, uint64_t pixels, uint64_t pool_bytes)
        : error(validation_error), frame_pixels(pixels), frame_pool_bytes(pool_bytes) {}

    FrameConfigError error;
    uint64_t frame_pixels;
    uint64_t frame_pool_bytes;
};

inline FrameConfigValidation validate_frame_configuration(int frame_width,
                                                          int frame_height,
                                                          std::size_t frame_pool_capacity,
                                                          uint64_t max_frame_pixels,
                                                          uint64_t max_frame_pool_bytes) {
    const uint64_t frame_pixels =
        static_cast<uint64_t>(frame_width) * static_cast<uint64_t>(frame_height);
    if (frame_pixels > max_frame_pixels) {
        return FrameConfigValidation(FrameConfigError::PixelLimitExceeded, frame_pixels, 0);
    }

    const uint64_t frame_pool_bytes =
        frame_pixels * 3ULL * static_cast<uint64_t>(frame_pool_capacity);
    if (frame_pool_bytes > max_frame_pool_bytes) {
        return FrameConfigValidation(
            FrameConfigError::PoolBudgetExceeded, frame_pixels, frame_pool_bytes);
    }

    return FrameConfigValidation(FrameConfigError::None, frame_pixels, frame_pool_bytes);
}

inline std::chrono::steady_clock::duration frame_interval_for_fps(int frame_fps) {
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::nanoseconds(1000000000LL / frame_fps));
}

template <typename T>
class BlockingQueue {
public:
    explicit BlockingQueue(std::size_t max_size) : max_size_(max_size), closed_(false) {}

    bool push(T item) {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_not_full_.wait(lock, [this]() { return closed_ || queue_.size() < max_size_; });
        if (closed_) {
            return false;
        }
        queue_.push(std::move(item));
        cv_not_empty_.notify_one();
        return true;
    }

    bool push_drop_oldest(T item, bool* dropped_oldest) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (closed_) {
            return false;
        }

        bool dropped = false;
        if (queue_.size() >= max_size_) {
            queue_.pop();
            dropped = true;
        }

        queue_.push(std::move(item));
        if (dropped_oldest) {
            *dropped_oldest = dropped;
        }
        cv_not_empty_.notify_one();
        return true;
    }

    bool pop(T& item) {
        item = T();
        std::unique_lock<std::mutex> lock(mutex_);
        cv_not_empty_.wait(lock, [this]() { return closed_ || !queue_.empty(); });
        if (queue_.empty()) {
            return false;
        }
        item = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return true;
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        cv_not_empty_.notify_all();
        cv_not_full_.notify_all();
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.size();
    }

private:
    std::size_t max_size_;
    std::queue<T> queue_;
    mutable std::mutex mutex_;
    std::condition_variable cv_not_empty_;
    std::condition_variable cv_not_full_;
    bool closed_;
};
