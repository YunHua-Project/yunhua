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

set(_yunhua_app_sources
    main.cpp
)

if(WIN32)
    set(YUNHUA_ICON_RC_LINE "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/resources/icons/yunhua.ico")
        set(YUNHUA_ICON_RC_LINE "IDI_ICON1 ICON \"${CMAKE_SOURCE_DIR}/resources/icons/yunhua.ico\"")
    endif()
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/yunhua.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/yunhua.rc"
        @ONLY
    )
    list(APPEND _yunhua_app_sources "${CMAKE_CURRENT_BINARY_DIR}/yunhua.rc")
endif()

qt_add_executable(yunhua
    ${_yunhua_app_sources}
)

target_link_libraries(yunhua
    PRIVATE
        yunhua_app
)

set_target_properties(yunhua PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
)

# 解析 windeployqt 与 vcpkg 路径（同时供 POST_BUILD 与 cmake --install 复用）
set(_windeployqt_cmd "")
if(WIN32)
    if(TARGET Qt6::windeployqt)
        set(_windeployqt_cmd "$<TARGET_FILE:Qt6::windeployqt>")
    else()
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt
            HINTS "${Qt6_DIR}/../../../bin"
        )
        if(WINDEPLOYQT_EXECUTABLE)
            set(_windeployqt_cmd "${WINDEPLOYQT_EXECUTABLE}")
        endif()
    endif()

    find_program(_windeployqt_install_exe windeployqt
        HINTS "${Qt6_DIR}/../../../bin"
    )
    find_program(_vcpkg_install_exe vcpkg
        HINTS "${Z_VCPKG_ROOT_DIR}" "C:/vcpkg"
    )
endif()

# Windows 下自动运行 windeployqt 复制 Qt 运行时 DLL 和平台插件，确保构建目录可直接运行
if(WIN32 AND YUNHUA_AUTO_DEPLOY AND _windeployqt_cmd)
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
if(WIN32)
    set(_yunhua_install_dir ".")
else()
    set(_yunhua_install_dir "${CMAKE_INSTALL_BINDIR}")
endif()

install(TARGETS yunhua
    BUNDLE DESTINATION .
    RUNTIME DESTINATION "${_yunhua_install_dir}"
)

if(EXISTS "${CMAKE_SOURCE_DIR}/resources/models")
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/resources/models"
        DESTINATION "${_yunhua_install_dir}"
    )
endif()

# Windows 生产安装规则：自动收集 MSVC CRT、vcpkg 第三方 DLL、ONNX Runtime 提供者与 Qt6 插件，
# 使 `cmake --install <buildDir> --prefix <stageDir>` 直接输出完整独立的绿色发布目录
if(WIN32)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${_yunhua_install_dir}")
    set(CMAKE_INSTALL_UCRT_LIBRARIES FALSE)
    include(InstallRequiredSystemLibraries)

    set(_yh_vcpkg_installed_dir "${VCPKG_INSTALLED_DIR}")
    set(_yh_vcpkg_triplet "${VCPKG_TARGET_TRIPLET}")
    configure_file(
        "${CMAKE_SOURCE_DIR}/cmake/DeployWindowsInstall.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/DeployWindowsInstall.cmake"
        @ONLY
    )
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/DeployWindowsInstall.cmake")
endif()
