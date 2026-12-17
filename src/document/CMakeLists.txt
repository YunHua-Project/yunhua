# yunhua_doc: 文档、图层树、选区、脏矩形合成与历史栈层（严禁依赖 Qt6::Widgets）
add_library(yunhua_doc STATIC
    LayerNode.h
    LayerNode.cpp
    SelectionMask.h
    SelectionMask.cpp
    HistoryManager.h
    HistoryManager.cpp
    DocumentProjection.h
    DocumentProjection.cpp
    Document.h
    Document.cpp
)

target_include_directories(yunhua_doc
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_doc
    PUBLIC
        yunhua_core
        yunhua_algo
        yunhua_compile_options
)
