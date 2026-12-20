# 示例：cmake -S . -B build -DTTC_LAYOUT_COMPILER=clang -DTTC_LAYOUT_FLAGS="--target=aarch64-none-elf"
#       cmake --build build --target ttc_layout
# 探测器单独使用 -x c，不把目标参数传给编译 TTC 本身的 C++ 编译器。
set(TTC_LAYOUT_COMPILER "${CMAKE_CXX_COMPILER}" CACHE STRING
    "GCC or Clang driver used to measure the target C ABI")
set(TTC_LAYOUT_FLAGS "" CACHE STRING
    "Target options for the layout probe, e.g. -m32 or --target=aarch64-none-elf")

get_filename_component(layout_cc "${TTC_LAYOUT_COMPILER}" PROGRAM)
if(NOT layout_cc)
    message(FATAL_ERROR "Cannot find TTC_LAYOUT_COMPILER: ${TTC_LAYOUT_COMPILER}")
endif()

set(layout_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(layout_output_dir "${layout_dir}/platform")
set(layout_def "${layout_output_dir}/target_layout.def")
set(layout_defs "${layout_def}" "${layout_output_dir}/target_alias.def"
                "${layout_output_dir}/target_features.def")
set(layout_types "${CMAKE_CURRENT_SOURCE_DIR}/include/ast/builtin_type.def")
# Makefile 生成器也需要在编译器或参数改变时重新生成。
set(layout_options_file "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/ttc-layout-options.txt")
file(CONFIGURE OUTPUT "${layout_options_file}"
     CONTENT "@layout_cc@\n@TTC_LAYOUT_FLAGS@\n" @ONLY)

add_custom_command(
    OUTPUT ${layout_defs}
    BYPRODUCTS "${layout_output_dir}/probe/target_layout.c" "${layout_output_dir}/probe/target_layout.s"
    COMMAND "${CMAKE_COMMAND}" "-DCC=${layout_cc}" "-DFLAGS=${TTC_LAYOUT_FLAGS}"
            "-DTYPES=${layout_types}" "-DOUTPUT=${layout_def}"
            -P "${CMAKE_CURRENT_LIST_DIR}/GenerateLayout.cmake"
    DEPENDS "${layout_types}" "${layout_cc}" "${layout_options_file}"
            "${CMAKE_CURRENT_LIST_DIR}/GenerateLayout.cmake"
            "${CMAKE_CURRENT_LIST_DIR}/target_layout.c.in"
    COMMENT "Measuring C type layout with ${layout_cc} ${TTC_LAYOUT_FLAGS}"
    VERBATIM
)

# 使用方链接 ttc_layout 即可获得生成顺序和 platform/target.hpp 的搜索路径。
add_library(ttc_layout INTERFACE ${layout_defs})
target_include_directories(ttc_layout INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${layout_dir}")

add_custom_target(show_platform
    COMMAND "${CMAKE_COMMAND}" -E echo "${layout_cc} ${TTC_LAYOUT_FLAGS}"
    COMMAND "${CMAKE_COMMAND}" -E echo "${layout_output_dir}"
    COMMAND "${CMAKE_COMMAND}" -E cat ${layout_defs}
    COMMENT "Showing the selected C target and its generated tables"
    VERBATIM
)
add_dependencies(show_platform ttc_layout)
