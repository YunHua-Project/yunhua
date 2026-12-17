# yunhua_mod_tutorial: 独立教程模块（古籍修复教程 & 书画修复教程，不依赖重型编辑器层）
add_library(yunhua_mod_tutorial STATIC
    TutorialWorkspace.h
    TutorialWorkspace.cpp
)

target_include_directories(yunhua_mod_tutorial
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(yunhua_mod_tutorial
    PUBLIC
        yunhua_core
        Qt6::Widgets
        yunhua_compile_options
)
