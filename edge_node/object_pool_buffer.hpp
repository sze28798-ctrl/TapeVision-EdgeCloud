#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <utility>
#include <vector>

template <typename T>
class ObjectPoolBuffer {
public:
    using Factory = std::function<std::unique_ptr<T>()>;

    class CustomDeleter {
    public:
        CustomDeleter() noexcept : pool_(nullptr) {}
        explicit CustomDeleter(ObjectPoolBuffer* pool) noexcept : pool_(pool) {}

        void operator()(T* ptr) const noexcept {
            if (pool_ && ptr) {
                pool_->release(ptr);
            }
        }

    private:
        ObjectPoolBuffer* pool_;
    };

    using Ptr = std::unique_ptr<T, CustomDeleter>;

    ObjectPoolBuffer(std::size_t capacity, Factory factory)
        : shutdown_(false) {
        if (capacity == 0) {
            throw std::invalid_argument("ObjectPoolBuffer capacity must be greater than zero");
        }
        if (!factory) {
            throw std::invalid_argument("ObjectPoolBuffer factory must be valid");
        }

        storage_.reserve(capacity);
        for (std::size_t i = 0; i < capacity; ++i) {
            std::unique_ptr<T> item = factory();
            if (!item) {
                throw std::runtime_error("ObjectPoolBuffer factory returned nullptr");
            }
            available_.push(item.get());
            storage_.push_back(std::move(item));
        }
    }

    explicit ObjectPoolBuffer(std::size_t capacity)
        : ObjectPoolBuffer(capacity, []() { return std::unique_ptr<T>(new T()); }) {}

    ObjectPoolBuffer(const ObjectPoolBuffer&) = delete;
    ObjectPoolBuffer& operator=(const ObjectPoolBuffer&) = delete;

    ~ObjectPoolBuffer() {
        shutdown();
    }

    Ptr acquire() {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this]() { return shutdown_ || !available_.empty(); });

        if (shutdown_) {
            return Ptr(nullptr, CustomDeleter());
        }

        T* ptr = available_.front();
        available_.pop();
        return Ptr(ptr, CustomDeleter(this));
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            shutdown_ = true;
        }
        cv_.notify_all();
    }

    bool is_shutdown() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return shutdown_;
    }

    std::size_t capacity() const noexcept {
        return storage_.size();
    }

    std::size_t available() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return available_.size();
    }

private:
    void release(T* ptr) noexcept {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            available_.push(ptr);
        }
        cv_.notify_one();
    }

    std::vector<std::unique_ptr<T> > storage_;
    std::queue<T*> available_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool shutdown_;
};
