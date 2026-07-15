cmake_minimum_required(VERSION 3.10)

project(TapeVisionEdgeNode LANGUAGES CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TAPEVISION_BUILD_EDGE_NODE "Build the CUDA/TensorRT edge-node executable" ON)
option(TAPEVISION_USE_REAL_STORAGE_CLIENTS
    "Use AWS SDK for C++ S3, MySQL Connector/C++ and hiredis instead of replay storage"
    OFF)
set(TENSORRT_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/TensorRT-8.6.1.6"
    CACHE PATH
    "TensorRT installation root")

find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

set(TAPEVISION_STORAGE_BACKEND_SOURCE storage_backends.cpp)
set(TAPEVISION_STORAGE_BACKEND_INCLUDE_DIRS "")
set(TAPEVISION_STORAGE_BACKEND_LIBS "")

if(TAPEVISION_USE_REAL_STORAGE_CLIENTS)
    find_package(AWSSDK REQUIRED COMPONENTS s3)
    find_path(MYSQLCPPCONN_INCLUDE_DIR
        cppconn/driver.h
    )
    find_library(MYSQLCPPCONN_LIBRARY
        NAMES mysqlcppconn
    )
    find_path(HIREDIS_INCLUDE_DIR
        hiredis/hiredis.h
    )
    find_library(HIREDIS_LIBRARY
        NAMES hiredis
    )

    if(NOT MYSQLCPPCONN_INCLUDE_DIR OR NOT MYSQLCPPCONN_LIBRARY)
        message(FATAL_ERROR
            "MySQL Connector/C++ was not found. Install mysql-connector-c++ development files.")
    endif()
    if(NOT HIREDIS_INCLUDE_DIR OR NOT HIREDIS_LIBRARY)
        message(FATAL_ERROR
            "hiredis was not found. Install hiredis development files.")
    endif()

    set(TAPEVISION_STORAGE_BACKEND_SOURCE storage_backends_sdk.cpp)
    list(APPEND TAPEVISION_STORAGE_BACKEND_INCLUDE_DIRS
        ${MYSQLCPPCONN_INCLUDE_DIR}
        ${HIREDIS_INCLUDE_DIR}
    )
    list(APPEND TAPEVISION_STORAGE_BACKEND_LIBS
        ${AWSSDK_LINK_LIBRARIES}
        ${MYSQLCPPCONN_LIBRARY}
        ${HIREDIS_LIBRARY}
    )
endif()

add_executable(tapevision_edge_node_tests
    tests/app_config_event_logger_test.cpp
    app_config.cpp
    defect_filter.cpp
    event_logger.cpp
    frame_source.cpp
    frame_preprocessor.cpp
    pending_defect_store.cpp
    ${TAPEVISION_STORAGE_BACKEND_SOURCE}
    storage_service.cpp
)

target_include_directories(tapevision_edge_node_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${TAPEVISION_STORAGE_BACKEND_INCLUDE_DIRS}
)

target_link_libraries(tapevision_edge_node_tests PRIVATE
    ${OpenCV_LIBS}
    Threads::Threads
    ${TAPEVISION_STORAGE_BACKEND_LIBS}
)

add_test(NAME tapevision_edge_node_tests COMMAND tapevision_edge_node_tests)

if(TAPEVISION_BUILD_EDGE_NODE)
    enable_language(CUDA)
    set(CMAKE_CUDA_STANDARD 14)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    set(CMAKE_CUDA_ARCHITECTURES 89)

    find_path(TENSORRT_INCLUDE_DIR
        NvInfer.h
        HINTS
            "${TENSORRT_ROOT}/include"
    )
    find_library(TENSORRT_NVINFER_LIBRARY
        NAMES nvinfer
        HINTS
            "${TENSORRT_ROOT}/lib"
            "${TENSORRT_ROOT}/lib64"
            "${TENSORRT_ROOT}/targets/x86_64-linux-gnu/lib"
    )
    find_library(TENSORRT_NVINFER_PLUGIN_LIBRARY
        NAMES nvinfer_plugin
        HINTS
            "${TENSORRT_ROOT}/lib"
            "${TENSORRT_ROOT}/lib64"
            "${TENSORRT_ROOT}/targets/x86_64-linux-gnu/lib"
    )

    if(NOT TENSORRT_INCLUDE_DIR OR
       NOT TENSORRT_NVINFER_LIBRARY OR
       NOT TENSORRT_NVINFER_PLUGIN_LIBRARY)
        message(FATAL_ERROR
            "TensorRT was not found under TENSORRT_ROOT=${TENSORRT_ROOT}. "
            "Set -DTENSORRT_ROOT=/path/to/TensorRT.")
    endif()

    add_executable(tapevision_edge_node
        main_app.cpp
        pipeline_app.cpp
        trt_detector.cpp
        app_config.cpp
        defect_filter.cpp
        event_logger.cpp
        frame_source.cpp
        frame_preprocessor.cpp
        pending_defect_store.cpp
        ${TAPEVISION_STORAGE_BACKEND_SOURCE}
        storage_service.cpp
        cuda_pipeline.cu
        watchdog_handler.cpp
        tensorrtx/yolov8/src/preprocess.cu
        tensorrtx/yolov8/src/postprocess.cpp
        tensorrtx/yolov8/plugin/yololayer.cu
    )

    target_include_directories(tapevision_edge_node PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/tensorrtx/yolov8/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tensorrtx/yolov8/plugin
        ${TENSORRT_INCLUDE_DIR}
        ${OpenCV_INCLUDE_DIRS}
        ${TAPEVISION_STORAGE_BACKEND_INCLUDE_DIRS}
    )

    target_link_libraries(tapevision_edge_node PRIVATE
        ${OpenCV_LIBS}
        Threads::Threads
        dl
        cudart
        ${TENSORRT_NVINFER_LIBRARY}
        ${TENSORRT_NVINFER_PLUGIN_LIBRARY}
        ${TAPEVISION_STORAGE_BACKEND_LIBS}
    )

    set_target_properties(tapevision_edge_node PROPERTIES
        CUDA_SEPARABLE_COMPILATION ON
    )
endif()
