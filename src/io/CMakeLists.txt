# yunhua_io: 工程持久化 (.yhproj) 与图像编解码层（含 libtiff 专业 TIFF 编解码，不依赖 Qt6::Widgets）
find_package(TIFF REQUIRED)

add_library(yunhua_io STATIC
    TiffCodec.h
    TiffCodec.cpp
    ImageCodecService.h
    ImageCodecService.cpp
    ImageExportService.h
    ImageExportService.cpp
    FastTileCodec.h
    FastTileCodec.cpp
    ProjectFormatV2.h
    ProjectSerializer.h
    ProjectSerializer.cpp
    BookProjectSerializer.h
    BookProjectSerializer.cpp
)

target_include_directories(yunhua_io
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_io
    PUBLIC
        yunhua_doc
        yunhua_book
        Qt6::Gui
        yunhua_compile_options
    PRIVATE
        TIFF::TIFF
)
