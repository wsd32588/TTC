cmake_minimum_required(VERSION 3.20)

project(TTC_Project
    VERSION 0.1.0
    DESCRIPTION "Tiny Three C (TTC) Compiler & TinyLisp Interpreter"
    LANGUAGES CXX C
)

# 1. 全局标准与工具链辅助设置
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 自动生成 compile_commands.json，方便 Emacs (eglot / lsp-mode / clangd) 跳转补全
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/platform/TargetLayout.cmake)

# 默认开启 Debug 模式（方便开发期使用 GDB/ASAN 调试）
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# 统一严格编译警告（尽早拦截未定义行为与类型隐式截断）
add_library(project_warnings INTERFACE)
if(MSVC)
    target_compile_options(project_warnings INTERFACE /W4 /permissive-)
else()
    target_compile_options(project_warnings INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wconversion
        -Wsign-conversion
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    )
endif()

add_library(ttc_eval STATIC src/eval/evaluator.cpp)
target_include_directories(ttc_eval PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ttc_eval PRIVATE project_warnings PUBLIC ttc_layout)

# 共享全部 C++ 对象。只有宿主版前端包含宿主 C 编译器生成的字符分类函数。
add_library(ttc_frontend_core OBJECT
    src/lexer/lexer.cpp
    src/macro/macro.cpp
    src/parser/parser.cpp
    src/parser/tags.cpp
    src/preprocessor/preprocessor.cpp
    src/source_file.cpp
)
target_link_libraries(ttc_frontend_core PRIVATE project_warnings ttc_layout)
add_library(ttc_frontend STATIC bootstrap/lexer.c $<TARGET_OBJECTS:ttc_frontend_core>)
target_include_directories(ttc_frontend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ttc_frontend PRIVATE project_warnings  PUBLIC ttc_layout)

add_library(ttc_ir STATIC
    src/ir/dump.cpp
    src/ir/ir_builder.cpp
    src/ir/verify.cpp
    src/abi/mangle.cpp
)
target_include_directories(ttc_ir PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ttc_ir PRIVATE project_warnings ttc_eval ttc_layout)

add_library(ttc_codegen STATIC src/codegen/x86_64.cpp)
target_include_directories(ttc_codegen PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ttc_codegen PRIVATE project_warnings)

add_library(ttc_driver OBJECT
    src/main.cpp
    src/cli/driver.cpp
    src/cli/options.cpp
    src/cli/token_dump.cpp
    src/cli/preprocess.cpp
    src/cli/assembly.cpp
)
target_link_libraries(ttc_driver PRIVATE project_warnings ttc_layout)
add_executable(ttc $<TARGET_OBJECTS:ttc_driver>)
target_link_libraries(ttc PRIVATE ttc_frontend ttc_ir ttc_codegen)

include(CTest)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"
   AND NOT CMAKE_CROSSCOMPILING AND NOT TTC_LAYOUT_FLAGS)
    option(TTC_BOOTSTRAP "Build two generations of TTC's C subset" ON)
    if(TTC_BOOTSTRAP)
        add_subdirectory(bootstrap)
    endif()
endif()
if(BUILD_TESTING AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_executable(test_result test/result.cpp)
    target_include_directories(test_result PRIVATE include)
    target_link_libraries(test_result PRIVATE project_warnings)
    # 这份独立测试以 assert 执行检查。诊断测试则保留各构建模式的 NDEBUG。
    target_compile_options(test_result PRIVATE -UNDEBUG)
    add_test(NAME result.core COMMAND test_result)

    add_executable(test_diagnostic test/diagnostic.cpp)
    target_include_directories(test_diagnostic PRIVATE include)
    target_link_libraries(test_diagnostic PRIVATE project_warnings)
    add_test(NAME result.diagnostic COMMAND test_diagnostic)

    add_executable(test_arithmetic test/arithmetic.cpp)
    target_include_directories(test_arithmetic PRIVATE include)
    target_link_libraries(test_arithmetic PRIVATE project_warnings)
    add_test(NAME arithmetic.boundaries COMMAND test_arithmetic)

    add_executable(test_expressions test/expressions.cpp)
    target_link_libraries(test_expressions PRIVATE project_warnings ttc_frontend ttc_eval)
    add_test(NAME arithmetic.expressions COMMAND test_expressions)

    add_executable(test_preprocessor test/preprocessor.cpp)
    target_link_libraries(test_preprocessor PRIVATE project_warnings ttc_frontend)
    # 单元测试直接验证 push_file 内部路径，不额外扩大 Preprocessor 公开接口。
    target_compile_options(test_preprocessor PRIVATE -fno-access-control)
    add_test(NAME preprocessor.core COMMAND test_preprocessor "${CMAKE_CURRENT_BINARY_DIR}")

    add_executable(test_functions test/functions.cpp)
    target_link_libraries(test_functions PRIVATE project_warnings ttc_frontend ttc_eval)
    add_test(NAME parser.functions COMMAND test_functions)

    add_executable(test_calls test/calls.cpp)
    target_link_libraries(test_calls PRIVATE project_warnings ttc_frontend ttc_eval)
    add_test(NAME parser.calls COMMAND test_calls)

    add_executable(test_indexed_vector test/indexed_vector.cpp)
    target_include_directories(test_indexed_vector PRIVATE include)
    target_link_libraries(test_indexed_vector PRIVATE project_warnings)
    add_test(NAME ast.indexed_vector COMMAND test_indexed_vector)

    add_executable(test_expr_table test/expr_table.cpp)
    target_link_libraries(test_expr_table PRIVATE project_warnings ttc_eval)
    add_test(NAME ast.expr_table COMMAND test_expr_table)

    add_executable(test_builtin_type test/builtin_type.cpp)
    target_link_libraries(test_builtin_type PRIVATE project_warnings ttc_ir ttc_layout)
    add_test(NAME ast.builtin_type COMMAND test_builtin_type)

    add_executable(test_integer_promotion test/integer_promotion.cpp)
    target_link_libraries(test_integer_promotion PRIVATE project_warnings ttc_layout)
    add_test(NAME sema.integer_promotion COMMAND test_integer_promotion)

    # 跟踪这个具体文件，首次添加 TypeView 时自动启用契约测试。
    file(GLOB type_view_header CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/sema/type_view.hpp")
    if(type_view_header)
        add_executable(test_type_view test/type_view.cpp)
        target_link_libraries(test_type_view PRIVATE project_warnings ttc_layout)
        add_test(NAME sema.type_view COMMAND test_type_view)
    endif()

    # 交叉目标也能校验。让目标 C 编译器直接检查生成值，无需链接或运行目标程序。
    separate_arguments(layout_options NATIVE_COMMAND "${TTC_LAYOUT_FLAGS}")
    add_test(NAME target.layout
        COMMAND "${layout_cc}" ${layout_options} -x c -std=c11 -ffreestanding
                -fsyntax-only "-I${layout_dir}" "${CMAKE_CURRENT_SOURCE_DIR}/test/target_layout.c")

    add_executable(test_ir_instruction test/ir_instruction.cpp)
    target_include_directories(test_ir_instruction PRIVATE include)
    target_link_libraries(test_ir_instruction PRIVATE project_warnings)
    add_test(NAME ir.instruction COMMAND test_ir_instruction)

    add_executable(test_ir_function test/ir_function.cpp)
    target_include_directories(test_ir_function PRIVATE include)
    target_link_libraries(test_ir_function PRIVATE project_warnings)
    # 只给这个测试开放访问，以核对指令表和常量池的原始内容。
    target_compile_options(test_ir_function PRIVATE -fno-access-control)
    add_test(NAME ir.function COMMAND test_ir_function)

    # 独立可执行文件，只有这项测试使用缩小的 ConstId 范围。
    add_executable(test_ir_constant_limit test/ir_constant_limit.cpp)
    target_include_directories(test_ir_constant_limit PRIVATE include)
    target_link_libraries(test_ir_constant_limit PRIVATE project_warnings)
    add_test(NAME ir.constant_limit COMMAND test_ir_constant_limit)

    add_executable(test_ir_dump test/ir_dump.cpp)
    target_link_libraries(test_ir_dump PRIVATE project_warnings ttc_ir)
    add_test(NAME ir.dump COMMAND test_ir_dump)

    add_executable(test_ir_builder test/ir_builder.cpp)
    target_link_libraries(test_ir_builder PRIVATE project_warnings ttc_frontend ttc_ir)
    # 仅单元测试直接检查 lower_expr 和 lower_function 的返回值。
    target_compile_options(test_ir_builder PRIVATE -fno-access-control)
    add_test(NAME ir.builder COMMAND test_ir_builder)

    add_executable(test_ir_folding test/ir_folding.cpp)
    target_link_libraries(test_ir_folding PRIVATE project_warnings ttc_frontend ttc_ir)
    add_test(NAME ir.folding COMMAND test_ir_folding)

    add_executable(test_ir_stmt test/ir_stmt.cpp)
    target_link_libraries(test_ir_stmt PRIVATE project_warnings ttc_frontend ttc_ir)
    # lower_stmt 目前是私有函数，只在这个测试中直接验证其返回状态。
    target_compile_options(test_ir_stmt PRIVATE -fno-access-control)
    add_test(NAME ir.stmt_flow COMMAND test_ir_stmt flow)
    add_test(NAME ir.stmt_errors COMMAND test_ir_stmt errors)

    add_executable(test_ir_module test/ir_module.cpp)
    target_link_libraries(test_ir_module PRIVATE project_warnings ttc_frontend ttc_ir)
    add_test(NAME ir.module COMMAND test_ir_module)

    add_executable(test_ir_verify test/ir_verify.cpp)
    target_link_libraries(test_ir_verify PRIVATE project_warnings ttc_frontend ttc_ir)
    # 仅测试代码可以构造 append() 已经拦截的非法指令。
    target_compile_options(test_ir_verify PRIVATE -fno-access-control)
    add_test(NAME ir.verify COMMAND test_ir_verify)

    if(UNIX AND NOT CMAKE_CROSSCOMPILING)
        add_test(NAME cli.options
            COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test/cli_options.sh"
                    "$<TARGET_FILE:ttc>" "${CMAKE_CURRENT_BINARY_DIR}/Testing/cli-options")
        add_test(NAME preprocessor.macros
            COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test/macros.sh"
                    "$<TARGET_FILE:ttc>" "${CMAKE_C_COMPILER}"
                    "${CMAKE_CURRENT_BINARY_DIR}/Testing/macros")
    endif()

    # 这组测试会在本机汇编、链接并执行 TTC 生成的 Linux x86-64 程序。
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"
       AND NOT CMAKE_CROSSCOMPILING)
        add_executable(test_emit_expr test/emit_expr.cpp)
        target_link_libraries(test_emit_expr PRIVATE project_warnings ttc_frontend ttc_ir ttc_codegen)
        add_test(NAME cli.x86_64
            COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test/cli.sh"
                    "$<TARGET_FILE:ttc>" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/Testing/cli"
                    "$<TARGET_FILE:test_emit_expr>"
        )
        add_test(NAME cli.tags
            COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test/tags.sh"
                    "$<TARGET_FILE:ttc>" "${CMAKE_C_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/Testing/tags")
    endif()
endif()
