# yunhua_ai: 在线 AI 自动修复 API 异步推理抽象层（基于 Qt6::Network，零 QtWidgets 依赖）
add_library(yunhua_ai STATIC
    AiTypes.h
    IAiRestorationProvider.h
    OnlineApiRestorationProvider.h
    OnlineApiRestorationProvider.cpp
    ICalligraphyRecognitionProvider.h
    OnlineApiCalligraphyProvider.h
    OnlineApiCalligraphyProvider.cpp
    IRestorePromptProvider.h
    OnlineApiRestorePromptProvider.h
    OnlineApiRestorePromptProvider.cpp
)

target_include_directories(yunhua_ai
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_ai
    PUBLIC
        yunhua_core
        yunhua_algo
        Qt6::Network
        yunhua_compile_options
)
