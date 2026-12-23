# yunhua_app: 应用壳层、工作区路由与全局主题管理
add_library(yunhua_app STATIC
    IWorkspace.h
    AppShellWindow.h
    AppShellWindow.cpp
)

target_include_directories(yunhua_app
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(yunhua_app
    PUBLIC
        yunhua_mod_home
        yunhua_mod_painting
        yunhua_mod_ancient_book
        yunhua_mod_tutorial
        yunhua_compile_options
)

if(WIN32)
    target_link_libraries(yunhua_app PRIVATE dwmapi)
endif()

qt_add_executable(yunhua
    main.cpp
)

target_link_libraries(yunhua
    PRIVATE
        yunhua_app
)

set_target_properties(yunhua PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
)

# Windows 下自动运行 windeployqt 复制 Qt 运行时 DLL 和平台插件，确保可直接运行
if(WIN32 AND YUNHUA_AUTO_DEPLOY)
    if(TARGET Qt6::windeployqt)
        set(_windeployqt_cmd $<TARGET_FILE:Qt6::windeployqt>)
    else()
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt
            HINTS "${Qt6_DIR}/../../../bin"
        )
        set(_windeployqt_cmd "${WINDEPLOYQT_EXECUTABLE}")
    endif()

    if(_windeployqt_cmd)
        add_custom_command(TARGET yunhua POST_BUILD
            COMMAND "${_windeployqt_cmd}"
                $<$<CONFIG:Debug>:--debug>
                $<$<NOT:$<CONFIG:Debug>>:--release>
                --no-translations
                --no-compiler-runtime
                --no-system-d3d-compiler
                --no-opengl-sw
                "$<TARGET_FILE:yunhua>"
            COMMENT "Deploying Qt runtime dependencies for yunhua..."
        )
    endif()
endif()

if(WIN32)
    add_custom_command(TARGET yunhua POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
            "-DTARGET_FILE=$<TARGET_FILE:yunhua>"
            -P "${CMAKE_SOURCE_DIR}/cmake/EnsureMediumIntegrity.cmake"
        COMMENT "Checking Windows integrity level for yunhua..."
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/resources/models")
    add_custom_command(TARGET yunhua POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_SOURCE_DIR}/resources/models"
            "$<TARGET_FILE_DIR:yunhua>/models"
        COMMENT "Deploying offline ONNX models for yunhua..."
    )
endif()

include(GNUInstallDirs)
install(TARGETS yunhua
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
if(EXISTS "${CMAKE_SOURCE_DIR}/resources/models")
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/resources/models"
        DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()
