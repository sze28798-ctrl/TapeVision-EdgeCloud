#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <utility>

inline bool passes_defect_threshold(float confidence, float threshold) {
    return confidence > threshold;
}

enum class FrameConfigError {
    None,
    InvalidInput,
    ArithmeticOverflow,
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

namespace pipeline_runtime_detail {

constexpr int64_t kNanosecondsPerSecond = 1000000000LL;

inline bool checked_multiply(uint64_t lhs, uint64_t rhs, uint64_t* result) {
    if (lhs != 0 && rhs > std::numeric_limits<uint64_t>::max() / lhs) {
        *result = std::numeric_limits<uint64_t>::max();
        return false;
    }
    *result = lhs * rhs;
    return true;
}

}  // namespace pipeline_runtime_detail

inline FrameConfigValidation validate_frame_configuration(int frame_width,
                                                          int frame_height,
                                                          std::size_t frame_pool_capacity,
                                                          uint64_t max_frame_pixels,
                                                          uint64_t max_frame_pool_bytes) {
    if (frame_width <= 0 || frame_height <= 0 || frame_pool_capacity == 0) {
        return FrameConfigValidation(FrameConfigError::InvalidInput, 0, 0);
    }

    uint64_t frame_pixels = 0;
    if (!pipeline_runtime_detail::checked_multiply(static_cast<uint64_t>(frame_width),
                                                   static_cast<uint64_t>(frame_height),
                                                   &frame_pixels)) {
        return FrameConfigValidation(
            FrameConfigError::ArithmeticOverflow,
            std::numeric_limits<uint64_t>::max(),
            std::numeric_limits<uint64_t>::max());
    }
    if (frame_pixels > max_frame_pixels) {
        return FrameConfigValidation(FrameConfigError::PixelLimitExceeded, frame_pixels, 0);
    }

    uint64_t frame_bytes = 0;
    uint64_t frame_pool_bytes = 0;
    if (!pipeline_runtime_detail::checked_multiply(frame_pixels, 3ULL, &frame_bytes) ||
        !pipeline_runtime_detail::checked_multiply(
            frame_bytes, static_cast<uint64_t>(frame_pool_capacity), &frame_pool_bytes)) {
        return FrameConfigValidation(
            FrameConfigError::ArithmeticOverflow,
            frame_pixels,
            std::numeric_limits<uint64_t>::max());
    }
    if (frame_pool_bytes > max_frame_pool_bytes) {
        return FrameConfigValidation(
            FrameConfigError::PoolBudgetExceeded, frame_pixels, frame_pool_bytes);
    }

    return FrameConfigValidation(FrameConfigError::None, frame_pixels, frame_pool_bytes);
}

inline std::chrono::steady_clock::duration frame_interval_for_fps(int frame_fps) {
    if (frame_fps <= 0 || frame_fps > pipeline_runtime_detail::kNanosecondsPerSecond) {
        throw std::invalid_argument("frame FPS must be between 1 and 1000000000");
    }
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::nanoseconds(pipeline_runtime_detail::kNanosecondsPerSecond / frame_fps));
}

enum class QueuePopResult {
    Item,
    Timeout,
    Closed
};

template <typename T>
class BlockingQueue {
public:
    explicit BlockingQueue(std::size_t max_size) : max_size_(max_size), closed_(false) {
        if (max_size_ == 0) {
            throw std::invalid_argument("BlockingQueue capacity must be greater than zero");
        }
    }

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

    bool pop_releasing_previous(T& item) {
        {
            T previous_item(std::move(item));
        }
        return pop(item);
    }

    template <typename Rep, typename Period>
    QueuePopResult pop_releasing_previous_for(
        T& item,
        const std::chrono::duration<Rep, Period>& timeout) {
        {
            T previous_item(std::move(item));
        }

        std::unique_lock<std::mutex> lock(mutex_);
        if (!cv_not_empty_.wait_for(
                lock, timeout, [this]() { return closed_ || !queue_.empty(); })) {
            return QueuePopResult::Timeout;
        }
        if (queue_.empty()) {
            return QueuePopResult::Closed;
        }

        item = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return QueuePopResult::Item;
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
