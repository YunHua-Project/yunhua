# yunhua_mod_ancient_book: 独立「古籍修复」工作区模块（与书画修复完全解耦）
add_library(yunhua_mod_ancient_book STATIC
    BookToolId.h
    BookSceneAdapter.h
    BookSceneAdapter.cpp
    BookPageStripWidget.h
    BookPageStripWidget.cpp
    BookBindingDialog.h
    BookBindingDialog.cpp
    BookCalligraphyDialog.h
    BookCalligraphyDialog.cpp
    BookInspectorPanel.h
    BookInspectorPanel.cpp
    AncientBookRestoreWorkspace.h
    AncientBookRestoreWorkspace.cpp
)

target_include_directories(yunhua_mod_ancient_book
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(yunhua_mod_ancient_book
    PUBLIC
        yunhua_book
        yunhua_io
        yunhua_editor_kit
        yunhua_compile_options
)

qt_add_resources(yunhua_mod_ancient_book "book_binding_cards"
    PREFIX "/binding"
    BASE "${PROJECT_SOURCE_DIR}/resources/binding"
    FILES
        "${PROJECT_SOURCE_DIR}/resources/binding/cards/card_scroll.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/cards/card_whirlwind.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/cards/card_accordion.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/cards/card_butterfly.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/cards/card_wrapped_back.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/cards/card_palm_leaf.jpg"
)
