cmake_minimum_required(VERSION 3.22)

project(yunhua
    VERSION 0.1.0
    DESCRIPTION "Yunhua - Ancient Book & Painting Restoration Studio"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(YUNHUA_BUILD_TESTS "Build unit tests with Qt6::Test" ON)
option(YUNHUA_AUTO_DEPLOY "Run windeployqt automatically after building on Windows" ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network)
qt_standard_project_setup()

# 公共编译选项接口目标，统一警告级别与 UTF-8 源码编码
add_library(yunhua_compile_options INTERFACE)
if(MSVC)
    target_compile_options(yunhua_compile_options INTERFACE /utf-8 /W4)
else()
    target_compile_options(yunhua_compile_options INTERFACE -Wall -Wextra)
endif()

# 严格按依赖有向无环图 (DAG) 添加子模块，在编译期阻断反向依赖与横向耦合
add_subdirectory(src/core)
add_subdirectory(src/algo)
add_subdirectory(src/document)
add_subdirectory(src/book)
add_subdirectory(src/io)
add_subdirectory(src/ai)
add_subdirectory(src/editor_kit)

add_subdirectory(src/modules/home)
add_subdirectory(src/modules/painting_restore)
add_subdirectory(src/modules/ancient_book_restore)
add_subdirectory(src/modules/tutorials)

add_subdirectory(src/app)

if(YUNHUA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
