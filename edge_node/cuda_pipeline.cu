#include "cuda_pipeline.hpp"

#include <iostream>

namespace {

__global__ void resize_bgr_to_rgb_chw_kernel(const unsigned char* src,
                                             int src_width,
                                             int src_height,
                                             int src_step,
                                             float* dst,
                                             int dst_width,
                                             int dst_height) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    const int b = blockIdx.z;

    if (x >= dst_width || y >= dst_height) {
        return;
    }

    const float scale_x = static_cast<float>(src_width) / static_cast<float>(dst_width);
    const float scale_y = static_cast<float>(src_height) / static_cast<float>(dst_height);
    int src_x = static_cast<int>((static_cast<float>(x) + 0.5f) * scale_x);
    int src_y = static_cast<int>((static_cast<float>(y) + 0.5f) * scale_y);

    src_x = min(max(src_x, 0), src_width - 1);
    src_y = min(max(src_y, 0), src_height - 1);

    const unsigned char* pixel = src + b * src_height * src_step + src_y * src_step + src_x * 3;
    const int plane = dst_width * dst_height;
    float* batch_dst = dst + b * 3 * plane;
    const int dst_idx = y * dst_width + x;

    batch_dst[0 * plane + dst_idx] = static_cast<float>(pixel[2]) / 255.0f;
    batch_dst[1 * plane + dst_idx] = static_cast<float>(pixel[1]) / 255.0f;
    batch_dst[2 * plane + dst_idx] = static_cast<float>(pixel[0]) / 255.0f;
}

__global__ void resize_bgr_ptrs_to_rgb_chw_kernel(const unsigned char* const* src_batch,
                                                  int src_width,
                                                  int src_height,
                                                  int src_step,
                                                  float* dst,
                                                  int dst_width,
                                                  int dst_height) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    const int b = blockIdx.z;

    if (x >= dst_width || y >= dst_height) {
        return;
    }

    const unsigned char* src = src_batch[b];
    if (!src) {
        return;
    }

    const float scale_x = static_cast<float>(src_width) / static_cast<float>(dst_width);
    const float scale_y = static_cast<float>(src_height) / static_cast<float>(dst_height);
    int src_x = static_cast<int>((static_cast<float>(x) + 0.5f) * scale_x);
    int src_y = static_cast<int>((static_cast<float>(y) + 0.5f) * scale_y);

    src_x = min(max(src_x, 0), src_width - 1);
    src_y = min(max(src_y, 0), src_height - 1);

    const unsigned char* pixel = src + src_y * src_step + src_x * 3;
    const int plane = dst_width * dst_height;
    float* batch_dst = dst + b * 3 * plane;
    const int dst_idx = y * dst_width + x;

    batch_dst[0 * plane + dst_idx] = static_cast<float>(pixel[2]) / 255.0f;
    batch_dst[1 * plane + dst_idx] = static_cast<float>(pixel[1]) / 255.0f;
    batch_dst[2 * plane + dst_idx] = static_cast<float>(pixel[0]) / 255.0f;
}

bool check_cuda(const cudaError_t err, const char* op) {
    if (err == cudaSuccess) {
        return true;
    }
    std::cerr << "[CudaPipeline] " << op << " failed: " << cudaGetErrorString(err) << std::endl;
    return false;
}

}  // namespace

CudaPipeline::CudaPipeline(int dst_width, int dst_height)
    : dst_width_(dst_width),
      dst_height_(dst_height),
      stream_(nullptr),
      device_bgr_(nullptr),
      device_bgr_bytes_(0) {
    if (cudaStreamCreateWithFlags(&stream_, cudaStreamNonBlocking) != cudaSuccess) {
        stream_ = nullptr;
    }
}

CudaPipeline::~CudaPipeline() {
    if (device_bgr_) {
        cudaFree(device_bgr_);
    }
    if (stream_) {
        cudaStreamDestroy(stream_);
    }
}

bool CudaPipeline::ensure_device_buffer(std::size_t bytes) const {
    if (bytes <= device_bgr_bytes_) {
        return true;
    }
    if (device_bgr_) {
        cudaFree(device_bgr_);
        device_bgr_ = nullptr;
        device_bgr_bytes_ = 0;
    }
    if (!check_cuda(cudaMalloc(reinterpret_cast<void**>(&device_bgr_), bytes), "cudaMalloc device_bgr")) {
        return false;
    }
    device_bgr_bytes_ = bytes;
    return true;
}

bool CudaPipeline::preprocess_async(const unsigned char* host_bgr,
                                    int src_width,
                                    int src_height,
                                    int src_step,
                                    float* device_chw,
                                    cudaStream_t external_stream) const {
    if (!host_bgr || !device_chw || src_width <= 0 || src_height <= 0 || src_step <= 0) {
        return false;
    }

    cudaStream_t active_stream = external_stream ? external_stream : stream_;
    if (!active_stream) {
        return false;
    }

    const std::size_t bytes = static_cast<std::size_t>(src_height) * static_cast<std::size_t>(src_step);
    if (!ensure_device_buffer(bytes)) {
        return false;
    }
    if (!check_cuda(cudaMemcpyAsync(device_bgr_, host_bgr, bytes, cudaMemcpyHostToDevice, active_stream),
                    "cudaMemcpyAsync host_bgr")) {
        return false;
    }

    const dim3 block(16, 16, 1);
    const dim3 grid((dst_width_ + block.x - 1) / block.x,
                    (dst_height_ + block.y - 1) / block.y,
                    1);

    resize_bgr_to_rgb_chw_kernel<<<grid, block, 0, active_stream>>>(
        device_bgr_, src_width, src_height, src_step, device_chw, dst_width_, dst_height_);
    return check_cuda(cudaGetLastError(), "resize_bgr_to_rgb_chw_kernel");
}

bool CudaPipeline::preprocess_batch_async(const unsigned char* const* host_bgr_batch,
                                          int batch_size,
                                          int src_width,
                                          int src_height,
                                          int src_step,
                                          float* device_chw_batch,
                                          cudaStream_t external_stream) const {
    if (!host_bgr_batch || batch_size <= 0 || !device_chw_batch || src_width <= 0 || src_height <= 0 || src_step <= 0) {
        return false;
    }

    cudaStream_t active_stream = external_stream ? external_stream : stream_;
    if (!active_stream) {
        return false;
    }

    const std::size_t frame_bytes = static_cast<std::size_t>(src_height) * static_cast<std::size_t>(src_step);
    const std::size_t total_bytes = frame_bytes * static_cast<std::size_t>(batch_size);
    const std::size_t ptr_bytes = sizeof(unsigned char*) * static_cast<std::size_t>(batch_size);
    if (!ensure_device_buffer(total_bytes + ptr_bytes)) {
        return false;
    }

    unsigned char* device_frames = device_bgr_;
    unsigned char** device_ptrs = reinterpret_cast<unsigned char**>(device_bgr_ + total_bytes);
    std::vector<unsigned char*> host_ptrs(static_cast<std::size_t>(batch_size), nullptr);
    for (int i = 0; i < batch_size; ++i) {
        unsigned char* dst_frame = device_frames + static_cast<std::size_t>(i) * frame_bytes;
        if (!check_cuda(cudaMemcpyAsync(dst_frame, host_bgr_batch[i], frame_bytes, cudaMemcpyHostToDevice, active_stream),
                        "cudaMemcpyAsync batch frame")) {
            return false;
        }
        host_ptrs[static_cast<std::size_t>(i)] = dst_frame;
    }
    if (!check_cuda(cudaMemcpyAsync(device_ptrs,
                                    host_ptrs.data(),
                                    ptr_bytes,
                                    cudaMemcpyHostToDevice,
                                    active_stream),
                    "cudaMemcpyAsync batch ptrs")) {
        return false;
    }

    const dim3 block(16, 16, 1);
    const dim3 grid((dst_width_ + block.x - 1) / block.x,
                    (dst_height_ + block.y - 1) / block.y,
                    batch_size);

    resize_bgr_ptrs_to_rgb_chw_kernel<<<grid, block, 0, active_stream>>>(
        const_cast<const unsigned char**>(device_ptrs), src_width, src_height, src_step, device_chw_batch, dst_width_, dst_height_);
    return check_cuda(cudaGetLastError(), "resize_bgr_ptrs_to_rgb_chw_kernel");
}
