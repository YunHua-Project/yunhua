# yunhua_mod_ancient_book: 独立「古籍修复」工作区模块（与书画修复完全解耦）
add_library(yunhua_mod_ancient_book STATIC
    AncientBookRestoreWorkspace.h
    AncientBookRestoreWorkspace.cpp
)

target_include_directories(yunhua_mod_ancient_book
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(yunhua_mod_ancient_book
    PUBLIC
        yunhua_editor_kit
        yunhua_compile_options
)
