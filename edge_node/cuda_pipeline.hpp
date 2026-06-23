#pragma once

#include <cstddef>
#include <vector>

#include <cuda_runtime.h>

class CudaPipeline {
public:
    CudaPipeline(int dst_width = 640, int dst_height = 640);
    ~CudaPipeline();

    CudaPipeline(const CudaPipeline&) = delete;
    CudaPipeline& operator=(const CudaPipeline&) = delete;

    bool preprocess_async(const unsigned char* host_bgr,
                          int src_width,
                          int src_height,
                          int src_step,
                          float* device_chw,
                          cudaStream_t external_stream = nullptr) const;

    bool preprocess_batch_async(const unsigned char* const* host_bgr_batch,
                                int batch_size,
                                int src_width,
                                int src_height,
                                int src_step,
                                float* device_chw_batch,
                                cudaStream_t external_stream = nullptr) const;

    cudaStream_t stream() const noexcept {
        return stream_;
    }

    int output_width() const noexcept {
        return dst_width_;
    }

    int output_height() const noexcept {
        return dst_height_;
    }

    std::size_t output_elements(int batch_size = 1) const noexcept {
        return static_cast<std::size_t>(batch_size) * 3U * dst_width_ * dst_height_;
    }

private:
    bool ensure_device_buffer(std::size_t bytes) const;

    int dst_width_;
    int dst_height_;
    cudaStream_t stream_;
    mutable unsigned char* device_bgr_;
    mutable std::size_t device_bgr_bytes_;
};
