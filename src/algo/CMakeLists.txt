# yunhua_algo: 纯 CPU/SIMD 图像算法层（仅依赖 yunhua_core，零 QtGui/Widgets 依赖）
find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc calib3d mcc dnn)
find_package(onnxruntime CONFIG REQUIRED)

add_library(yunhua_algo STATIC
    AutoColorOps.h
    AutoColorOps.cpp
    BlendMode.h
    BlendOps.h
    BlendOps.cpp
    book/BookCorrectionPipeline.h
    book/BookCorrectionPipeline.cpp
    book/BookFlattenerMath.h
    book/BookFlattenerMath.cpp
    book/BookFlattenerRuntime.h
    book/BookFlattenerRuntime.cpp
    book/BookOnnxRuntime.h
    book/BookOnnxRuntime.cpp
    book/BookScanEnhanceOps.h
    book/BookScanEnhanceOps.cpp
    book/BookTextLayoutOps.h
    book/BookTextLayoutOps.cpp
    BrushOps.h
    BrushOps.cpp
    ColorCorrectionParams.h
    ColorGradingOps.h
    ColorGradingOps.cpp
    ColorRangeOps.h
    ColorRangeOps.cpp
    HealingOps.h
    HealingOps.cpp
    HdRestoreOps.h
    HdRestoreOps.cpp
    LayerExtractionOps.h
    LayerExtractionOps.cpp
    matting/AiMattingTypes.h
    matting/AiMattingRuntime.h
    matting/AiMattingRuntime.cpp
    matting/AlphaMattingOps.h
    matting/AlphaMattingOps.cpp
    SelectionOps.h
    SelectionOps.cpp
    TransformOps.h
    TransformOps.cpp
)

target_include_directories(yunhua_algo
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_algo
    PUBLIC
        yunhua_core
        yunhua_compile_options
    PRIVATE
        opencv_core
        opencv_imgproc
        opencv_calib3d
        opencv_mcc
        opencv_dnn
        onnxruntime::onnxruntime
)
