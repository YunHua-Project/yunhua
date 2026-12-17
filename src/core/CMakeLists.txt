# yunhua_core: 无 UI 基础引擎层（严禁依赖 Qt6::Widgets / Qt6::Gui）
add_library(yunhua_core STATIC
    PixelFormat.h
    ColorTypes.h
    Tile.h
    Tile.cpp
    PaintDevice.h
    PaintDevice.cpp
    TiledPyramid.h
    TiledPyramid.cpp
    AppSettings.h
    AppSettings.cpp
    WorkspaceId.h
)

target_include_directories(yunhua_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_core
    PUBLIC
        Qt6::Core
        yunhua_compile_options
)
