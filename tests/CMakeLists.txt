find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
find_package(TIFF REQUIRED)

function(yh_add_unit_test target_name source_file)
    qt_add_executable(${target_name} ${source_file})
    target_link_libraries(${target_name} PRIVATE ${ARGN} Qt6::Test)
    set_target_properties(${target_name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )

    add_test(NAME ${target_name} COMMAND ${target_name})
    set_tests_properties(${target_name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins;YH_MODELS_DIR=${CMAKE_SOURCE_DIR}/resources/models"
    )
    if(WIN32)
        set_property(TEST ${target_name} APPEND PROPERTY
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        )
    endif()
endfunction()

yh_add_unit_test(test_core_tiles core/test_core_tiles.cpp yunhua_core yunhua_algo)
yh_add_unit_test(test_document_model document/test_document_model.cpp yunhua_doc yunhua_io)
yh_add_unit_test(test_book_document book/test_book_document.cpp yunhua_book yunhua_io yunhua_ai)
yh_add_unit_test(test_tiff_codec io/test_tiff_codec.cpp yunhua_io TIFF::TIFF)
yh_add_unit_test(test_app_workspaces ui/test_app_workspaces.cpp yunhua_app)
