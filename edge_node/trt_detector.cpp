#include "trt_detector.hpp"

#include <cassert>
#include <fstream>
#include <iostream>
#include <vector>

#include <cuda_runtime_api.h>
#include <opencv2/opencv.hpp>

#include "pipeline_runtime.hpp"
#include "tensorrtx/yolov8/include/cuda_utils.h"
#include "tensorrtx/yolov8/include/logging.h"
#include "tensorrtx/yolov8/include/postprocess.h"
#include "tensorrtx/yolov8/include/preprocess.h"

namespace {

const int kYoloV8OutputSize = kMaxNumOutputBbox * sizeof(Detection) / sizeof(float) + 1;

}  // namespace

class TensorRTDefectDetector::Impl {
public:
    Impl(const std::string& engine_path, float defect_threshold, int defect_class_id)
        : runtime_(nullptr),
          engine_(nullptr),
          context_(nullptr),
          stream_(nullptr),
          output_buffer_host_(nullptr),
          model_bboxes_(0),
          defect_threshold_(defect_threshold),
          defect_class_id_(defect_class_id),
          initialized_(false) {
        device_buffers_[0] = nullptr;
        device_buffers_[1] = nullptr;
        initialized_ = initialize(engine_path);
    }

    ~Impl() {
        if (stream_) {
            cudaStreamDestroy(stream_);
        }
        if (device_buffers_[0]) {
            cudaFree(device_buffers_[0]);
        }
        if (device_buffers_[1]) {
            cudaFree(device_buffers_[1]);
        }
        delete[] output_buffer_host_;
        if (initialized_) {
            cuda_preprocess_destroy();
        }
        delete context_;
        delete engine_;
        delete runtime_;
    }

    bool ready() const {
        return initialized_;
    }

    std::vector<DetectionBox> infer(cv::Mat& frame) {
        std::vector<DetectionBox> boxes;
        if (!initialized_ || frame.empty()) {
            return boxes;
        }

        std::vector<cv::Mat> img_batch;
        img_batch.push_back(frame);

        cuda_batch_preprocess(img_batch, static_cast<float*>(device_buffers_[0]), kInputW, kInputH, stream_);
        void* bindings[2] = {device_buffers_[0], device_buffers_[1]};
        if (!context_->enqueue(kBatchSize, bindings, stream_, nullptr)) {
            std::cerr << "[TensorRT] enqueue failed" << std::endl;
            return boxes;
        }

        CUDA_CHECK(cudaMemcpyAsync(output_buffer_host_,
                                   device_buffers_[1],
                                   kBatchSize * kYoloV8OutputSize * sizeof(float),
                                   cudaMemcpyDeviceToHost,
                                   stream_));
        CUDA_CHECK(cudaStreamSynchronize(stream_));

        std::vector<std::vector<Detection> > res_batch;
        batch_nms(res_batch, output_buffer_host_, kBatchSize, kYoloV8OutputSize, defect_threshold_, kNmsThresh);
        if (res_batch.empty()) {
            return boxes;
        }

        for (std::size_t i = 0; i < res_batch[0].size(); ++i) {
            Detection& det = res_batch[0][i];
            const int class_id = static_cast<int>(det.class_id);
            if (!passes_defect_threshold(det.conf, defect_threshold_)) {
                continue;
            }
            if (defect_class_id_ >= 0 && class_id != defect_class_id_) {
                continue;
            }

            DetectionBox box;
            box.box = get_rect(frame, det.bbox);
            box.confidence = det.conf;
            box.class_id = class_id;
            boxes.push_back(box);
        }

        return boxes;
    }

private:
    bool initialize(const std::string& engine_path) {
        const cudaError_t set_device_status = cudaSetDevice(kGpuId);
        if (set_device_status != cudaSuccess) {
            std::cerr << "[TensorRT] cudaSetDevice(" << kGpuId << ") failed: "
                      << cudaGetErrorString(set_device_status) << std::endl;
            return false;
        }

        std::ifstream file(engine_path.c_str(), std::ios::binary);
        if (!file.good()) {
            std::cerr << "[TensorRT] failed to open engine: " << engine_path << std::endl;
            return false;
        }

        file.seekg(0, file.end);
        const std::streamsize size = file.tellg();
        file.seekg(0, file.beg);
        if (size <= 0) {
            std::cerr << "[TensorRT] empty engine: " << engine_path << std::endl;
            return false;
        }

        std::vector<char> serialized_engine(static_cast<std::size_t>(size));
        if (!file.read(serialized_engine.data(), size)) {
            std::cerr << "[TensorRT] failed to read engine: " << engine_path << std::endl;
            return false;
        }

        runtime_ = nvinfer1::createInferRuntime(logger_);
        if (!runtime_) {
            std::cerr << "[TensorRT] createInferRuntime failed" << std::endl;
            return false;
        }

        engine_ = runtime_->deserializeCudaEngine(serialized_engine.data(), serialized_engine.size());
        if (!engine_) {
            std::cerr << "[TensorRT] deserializeCudaEngine failed" << std::endl;
            return false;
        }

        context_ = engine_->createExecutionContext();
        if (!context_) {
            std::cerr << "[TensorRT] createExecutionContext failed" << std::endl;
            return false;
        }

        if (engine_->getNbBindings() != 2) {
            std::cerr << "[TensorRT] expected 2 bindings, got " << engine_->getNbBindings() << std::endl;
            return false;
        }

        const int input_index = engine_->getBindingIndex(kInputTensorName);
        const int output_index = engine_->getBindingIndex(kOutputTensorName);
        if (input_index < 0 || output_index < 0) {
            std::cerr << "[TensorRT] missing input/output tensor names" << std::endl;
            return false;
        }

        CUDA_CHECK(cudaStreamCreate(&stream_));
        cuda_preprocess_init(kMaxInputImageSize);

        const nvinfer1::Dims out_dims = engine_->getBindingDimensions(output_index);
        model_bboxes_ = out_dims.nbDims > 0 ? out_dims.d[0] : kMaxNumOutputBbox;
        (void)model_bboxes_;

        CUDA_CHECK(cudaMalloc(&device_buffers_[input_index],
                              kBatchSize * 3 * kInputH * kInputW * sizeof(float)));
        CUDA_CHECK(cudaMalloc(&device_buffers_[output_index],
                              kBatchSize * kYoloV8OutputSize * sizeof(float)));
        output_buffer_host_ = new float[kBatchSize * kYoloV8OutputSize];

        std::cerr << "[TensorRT] loaded YOLOv8 engine: " << engine_path << std::endl;
        return true;
    }

    Logger logger_;
    nvinfer1::IRuntime* runtime_;
    nvinfer1::ICudaEngine* engine_;
    nvinfer1::IExecutionContext* context_;
    cudaStream_t stream_;
    void* device_buffers_[2];
    float* output_buffer_host_;
    int model_bboxes_;
    float defect_threshold_;
    int defect_class_id_;
    bool initialized_;
};

TensorRTDefectDetector::TensorRTDefectDetector(const std::string& engine_path,
                                               float defect_threshold,
                                               int defect_class_id)
    : impl_(new Impl(engine_path, defect_threshold, defect_class_id)) {}

TensorRTDefectDetector::~TensorRTDefectDetector() {
    delete impl_;
}

bool TensorRTDefectDetector::ready() const {
    return impl_->ready();
}

std::vector<DetectionBox> TensorRTDefectDetector::infer(cv::Mat& frame) {
    return impl_->infer(frame);
}
