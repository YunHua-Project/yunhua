# yunhua_mod_painting: 独立「书画修复」工作区模块（不依赖其他业务模块）
add_library(yunhua_mod_painting STATIC
    OriginalPaintingSceneAdapter.h
    OriginalPaintingSceneAdapter.cpp
    PaintingRestoreWorkspace.h
    PaintingRestoreWorkspace.cpp
)

target_include_directories(yunhua_mod_painting
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(yunhua_mod_painting
    PUBLIC
        yunhua_editor_kit
        yunhua_compile_options
)
