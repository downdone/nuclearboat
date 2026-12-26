# E01 · 从 PE 导入表检查守护、无窗口 SDK 测试、桌面宿主的实际直接依赖。
# 验证　ctest -L architecture。动态插件和干净机器的部署另行验收。
function(check_imports binary forbidden)
    execute_process(COMMAND "${objdump}" -p "${binary}"
        OUTPUT_VARIABLE imports COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX MATCHALL "DLL Name:[^\n\r]+" dependencies "${imports}")
    if(NOT dependencies OR dependencies MATCHES "${forbidden}")
        message(FATAL_ERROR "Unexpected imports for ${binary}: ${dependencies}")
    endif()
    foreach(required IN LISTS ARGN)
        if(NOT dependencies MATCHES "${required}")
            message(FATAL_ERROR "Missing ${required} in ${binary}")
        endif()
    endforeach()
endfunction()

# D05.2 独立守护必须能解开租约和恢复默认连接，不能装入 UI、业务库或内核监听管理。
check_imports("${guard}" "Qt[0-9]|[Ss][Qq][Ll]ite|[Ii][Pp][Hh][Ll][Pp][Aa][Pp][Ii]|[Ww][Ss]2_32"
    "[Ww][Ii][Nn][Ii][Nn][Ee][Tt]" "[Cc][Rr][Yy][Pp][Tt]32")
check_imports("${application}" "Qt6(Gui|Widgets|Network)" "Qt6Test")
check_imports("${entry}" "Qt6(Gui|Widgets|Network)" "Qt6Test")
if(desktop)
    get_filename_component(directory "${guard}" DIRECTORY)
    check_imports("${directory}/nuclearboat.exe" "Qt6Test|Qt6Quick|Qt6Qml" "Qt6Widgets")
    check_imports("${directory}/nuclearboat_desktop_startup_tests.exe"
        "Qt6Network|[Ss][Qq][Ll]ite|[Ww][Ii][Nn][Ii][Nn][Ee][Tt]" "Qt6Widgets" "Qt6Test")
endif()
