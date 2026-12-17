# yunhua_mod_home: 独立主界面启动器模块
add_library(yunhua_mod_home STATIC
    HomeWorkspace.h
    HomeWorkspace.cpp
)

target_include_directories(yunhua_mod_home
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(yunhua_mod_home
    PUBLIC
        yunhua_core
        Qt6::Widgets
        yunhua_compile_options
)
