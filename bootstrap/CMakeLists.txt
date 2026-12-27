# 同一份 C 源码。stage1 由宿主版 TTC 编译，stage2 由 stage1 编译。
# 不链接 libttc_frontend.a，漏生成符号时应当在链接阶段失败。
set(source "${CMAKE_CURRENT_SOURCE_DIR}/lexer.c")
set(previous ttc)
foreach(stage IN ITEMS 1 2)
    set(asm "${CMAKE_CURRENT_BINARY_DIR}/lexer${stage}.s")
    set(obj "${CMAKE_CURRENT_BINARY_DIR}/lexer${stage}.o")
    add_custom_command(
        OUTPUT "${asm}" "${obj}"
        COMMAND "${CMAKE_COMMAND}" "-DTTC=$<TARGET_FILE:${previous}>"
                "-DSOURCE=${source}" "-DOUTPUT=${asm}" -P "${CMAKE_CURRENT_SOURCE_DIR}/compile.cmake"
        COMMAND "${CMAKE_C_COMPILER}" -c "${asm}" -o "${obj}"
        DEPENDS ${previous} "${source}" "${CMAKE_CURRENT_SOURCE_DIR}/compile.cmake"
        COMMENT "Bootstrap stage ${stage}: ${previous} -S bootstrap/lexer.c"
        VERBATIM
    )
    set_source_files_properties("${obj}" PROPERTIES EXTERNAL_OBJECT TRUE)
    add_executable(ttc_stage${stage} "${obj}"
        $<TARGET_OBJECTS:ttc_driver> $<TARGET_OBJECTS:ttc_frontend_core>)
    target_link_libraries(ttc_stage${stage} PRIVATE ttc_ir ttc_codegen)
    set(previous ttc_stage${stage})
endforeach()

add_custom_target(bootstrap ALL
    COMMAND "${CMAKE_COMMAND}" -E compare_files lexer1.s lexer2.s
    COMMAND "${CMAKE_COMMAND}" -E compare_files lexer1.o lexer2.o
    DEPENDS ttc_stage2
    COMMENT "Comparing both generations of lexer assembly and objects"
    VERBATIM
)

if(BUILD_TESTING)
    add_executable(test_bootstrap_lexer ../test/bootstrap_lexer.c "${CMAKE_CURRENT_BINARY_DIR}/lexer2.o")
    # 两个目标使用同一个生成文件。Make 并行构建时只让 stage2 先生成一次。
    add_dependencies(test_bootstrap_lexer ttc_stage2)
    target_include_directories(test_bootstrap_lexer PRIVATE ../include)
    add_test(NAME bootstrap.bytes COMMAND test_bootstrap_lexer)
    add_test(NAME bootstrap.rebuild
        COMMAND bash "${PROJECT_SOURCE_DIR}/test/bootstrap.sh" "$<TARGET_FILE:ttc>"
            "$<TARGET_FILE:ttc_stage1>" "$<TARGET_FILE:ttc_stage2>"
            "${CMAKE_C_COMPILER}" "${source}" "${CMAKE_CURRENT_BINARY_DIR}")
endif()
