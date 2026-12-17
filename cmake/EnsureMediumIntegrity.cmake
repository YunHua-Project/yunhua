# Windows 下检查编译产物是否从父级工作目录继承了 Low Mandatory Integrity Level。
# 若继承了 Low 完整性级别，Windows CreateProcess 会将启动的进程降权至 Low (0x1000)，
# 导致无法向桌面/文档等 Medium (0x2000) 用户目录保存文件。
# 若当前构建进程具有相应权限，则自动将其重置为标准 Medium 完整性级别；否则给出清晰的提示而不中断构建。

if(NOT WIN32 OR NOT TARGET_FILE OR NOT EXISTS "${TARGET_FILE}")
    return()
endif()

execute_process(
    COMMAND icacls "${TARGET_FILE}"
    OUTPUT_VARIABLE _icacls_out
    ERROR_VARIABLE _icacls_err
    RESULT_VARIABLE _icacls_rc
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

if(NOT _icacls_rc EQUAL 0)
    return()
endif()

string(FIND "${_icacls_out}" "Low Mandatory Level" _has_low_il)
if(_has_low_il EQUAL -1)
    return()
endif()

execute_process(
    COMMAND icacls "${TARGET_FILE}" /setintegritylevel Medium
    OUTPUT_QUIET
    ERROR_QUIET
    RESULT_VARIABLE _set_rc
)

if(NOT _set_rc EQUAL 0)
    get_filename_component(_target_dir "${TARGET_FILE}" DIRECTORY)
    file(TO_NATIVE_PATH "${_target_dir}" _target_dir_native)
    message(STATUS
        "[yunhua] 注意：${TARGET_FILE} 从上级目录继承了 Windows Low Mandatory Integrity Level，"
        "直接运行可能无法向桌面/文档目录保存文件。请在管理员终端一次性执行："
        "icacls \"${_target_dir_native}\" /setintegritylevel \"(OI)(CI)Medium\" /T"
    )
endif()
