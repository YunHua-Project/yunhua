# yunhua_book: 古籍修复独立多页领域模型层（无 PS 组概念、零 QtWidgets 依赖、与 yunhua_doc 完全解耦）
add_library(yunhua_book STATIC
    BookTypes.h
    BookPage.h
    BookPage.cpp
    BookHistory.h
    BookHistory.cpp
    BookDocument.h
    BookDocument.cpp
    BookBindingComposer.h
    BookBindingComposer.cpp
)

target_include_directories(yunhua_book
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_book
    PUBLIC
        yunhua_core
        yunhua_algo
        Qt6::Core
        Qt6::Gui
        yunhua_compile_options
)

qt_add_resources(yunhua_book "book_binding_textures"
    PREFIX "/binding"
    BASE "${PROJECT_SOURCE_DIR}/resources/binding"
    FILES
        "${PROJECT_SOURCE_DIR}/resources/binding/textures/desk_walnut.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/textures/silk_ling.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/textures/brocade_indigo.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/textures/wood_rosewood.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/textures/xuan_paper.jpg"
        "${PROJECT_SOURCE_DIR}/resources/binding/textures/palm_leaf.jpg"
)
