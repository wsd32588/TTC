cmake_minimum_required(VERSION 3.20)

project(TTC_Project
    VERSION 0.1.0
    DESCRIPTION "Tiny Three C (TTC) Compiler & TinyLisp Interpreter"
    LANGUAGES CXX
)

# 1. 全局标准与工具链辅助设置
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 自动生成 compile_commands.json，方便 Emacs (eglot / lsp-mode / clangd) 跳转补全
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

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
        -fno-exceptions   # 保持与 TinyOS 自举子集一致，禁用异常与 RTTI
        -fno-rtti
    )
endif()

add_executable(ttc
    src/main.cpp
    src/cli/token_dump.cpp
    src/lexer/lexer.cpp
    src/macro/macro.cpp
    src/source_file.cpp
    src/preprocessor/preprocessor.cpp
)
target_include_directories(ttc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ttc PRIVATE project_warnings)
