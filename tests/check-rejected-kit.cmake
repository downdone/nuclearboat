# D00.1 · 独立构建树中污染缓存。必须因工具来源拒绝，其他配置失败不能充当通过。
# 验证 ctest -R windows_kit_rejects_mixed_tools。
execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${src}" -B "${probe}" -G Ninja
        "-DCMAKE_MAKE_PROGRAM:FILEPATH=${ninja}" "-DCMAKE_CXX_COMPILER:FILEPATH=${compiler}"
        "-DCMAKE_OBJDUMP:FILEPATH=${CMAKE_COMMAND}"
        "-DNUCLEARBOAT_ALLOW_COMPATIBILITY_KIT=${compat}"
        -DNUCLEARBOAT_BUILD_DESKTOP=OFF -DBUILD_TESTING=OFF
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE reason TIMEOUT 45)
if(NOT status OR NOT reason MATCHES "Mixed kit for OBJDUMP")
    message(FATAL_ERROR "Unexpected configuration result ${status}: ${log} ${reason}")
endif()
