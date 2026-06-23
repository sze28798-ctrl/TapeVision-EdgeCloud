cmake_minimum_required(VERSION 3.10)

project(TapeVisionEdgeNode LANGUAGES CXX CUDA)

enable_testing()

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CUDA_STANDARD 14)
set(CMAKE_CUDA_STANDARD_REQUIRED ON)
set(CMAKE_CUDA_ARCHITECTURES 89)

find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

add_executable(tapevision_edge_node
    main_app.cpp
    app_config.cpp
    event_logger.cpp
    pending_defect_store.cpp
    cuda_pipeline.cu
    stream_uploader.cpp
    watchdog_handler.cpp
    tensorrtx/yolov8/src/preprocess.cu
    tensorrtx/yolov8/src/postprocess.cpp
    tensorrtx/yolov8/plugin/yololayer.cu
)

target_include_directories(tapevision_edge_node PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/tensorrtx/yolov8/include
    ${CMAKE_CURRENT_SOURCE_DIR}/tensorrtx/yolov8/plugin
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/TensorRT-8.6.1.6/include
    ${OpenCV_INCLUDE_DIRS}
)

target_link_directories(tapevision_edge_node PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/TensorRT-8.6.1.6/targets/x86_64-linux-gnu/lib
)

target_link_libraries(tapevision_edge_node PRIVATE
    ${OpenCV_LIBS}
    Threads::Threads
    dl
    cudart
    nvinfer
    nvinfer_plugin
)

set_target_properties(tapevision_edge_node PROPERTIES
    CUDA_SEPARABLE_COMPILATION ON
)

add_executable(tapevision_edge_node_tests
    tests/app_config_event_logger_test.cpp
    app_config.cpp
    event_logger.cpp
    pending_defect_store.cpp
)

target_include_directories(tapevision_edge_node_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(tapevision_edge_node_tests PRIVATE
    ${OpenCV_LIBS}
    Threads::Threads
)

add_test(NAME tapevision_edge_node_tests COMMAND tapevision_edge_node_tests)
