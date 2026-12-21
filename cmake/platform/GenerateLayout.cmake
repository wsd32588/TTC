cmake_minimum_required(VERSION 3.20)

# 复用语言侧类型清单，按原来的 TypeId 顺序输出。void 没有对象布局。
file(STRINGS "${TYPES}" rows REGEX "^[ \t]*BUILTIN_TYPE")
if(NOT rows)
    message(FATAL_ERROR "No built-in types found in ${TYPES}")
endif()
set(measurements "")
set(names "")
set(associations "")
# 第三列是 C 类型（可含多个单词）。第四列是语言层的整数等级，不参与 ABI 探测。
set(identifier "[A-Za-z_][A-Za-z0-9_]*")
string(CONCAT builtin_pattern
    "^[ \t]*BUILTIN_TYPE[ \t]*\\([ \t]*(${identifier})[ \t]*,"
    "[ \t]*${identifier}[ \t]*,"
    "[ \t]*(${identifier}([ \t]+${identifier})*)[ \t]*,"
    "[ \t]*[0-9]+[ \t]*\\)[ \t]*$")
foreach(row IN LISTS rows)
    if(NOT row MATCHES "${builtin_pattern}")
        message(FATAL_ERROR "Invalid built-in type: ${row}")
    endif()
    set(name "${CMAKE_MATCH_1}")
    set(type "${CMAKE_MATCH_2}")
    list(LENGTH names index)
    list(APPEND names "${name}")
    if(type STREQUAL "void")
        set(void_name "${name}")
    else()
        string(APPEND measurements "    MEASURE(${name}, ${type});\n")
        list(APPEND associations "${type}: ${index}")
    endif()
endforeach()
list(JOIN associations ", " type_indices)

get_filename_component(output_dir "${OUTPUT}" DIRECTORY)
set(dir "${output_dir}/probe")
file(MAKE_DIRECTORY "${dir}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/target_layout.c.in" "${dir}/target_layout.c" @ONLY)
separate_arguments(options NATIVE_COMMAND "${FLAGS}")
execute_process(
    COMMAND "${CC}" ${options} -x c -std=c11 -ffreestanding -fno-lto -S
            "${dir}/target_layout.c" -o -
    OUTPUT_FILE "${dir}/target_layout.s"
    COMMAND_ERROR_IS_FATAL ANY
)

file(READ "${dir}/target_layout.s" assembly)
string(REGEX MATCH "TTC_TARGET_LAYOUT\\(([0-9]+), ([0-9]+), ([0-9]+)\\)" target "${assembly}")
if(NOT target)
    message(FATAL_ERROR "Missing target layout in ${dir}/target_layout.s")
endif()
set(bits_per_byte "${CMAKE_MATCH_1}")
set(pointer_size "${CMAKE_MATCH_2}")
set(pointer_alignment "${CMAKE_MATCH_3}")
math(EXPR pointer_bits "${bits_per_byte} * ${pointer_size}")
set(result "// target_layout.def (generated). Sizes and alignments are in target bytes.\n")
string(APPEND result "// Bits per byte, pointer size, pointer alignment\n${target}\n")
string(APPEND result "// BuiltinType, size, alignment, integer signedness. 0/0 means no object layout.\n")
set(signs None Signed Unsigned)
foreach(name IN LISTS names)
    if(name STREQUAL void_name)
        string(APPEND result "TTC_TYPE_LAYOUT(${name}, 0, 0, None)\n")
    elseif(assembly MATCHES "TTC_TYPE_LAYOUT\\(${name}, ([0-9]+), ([0-9]+), ([012])\\)")
        list(GET signs "${CMAKE_MATCH_3}" sign)
        string(APPEND result "TTC_TYPE_LAYOUT(${name}, ${CMAKE_MATCH_1}, ${CMAKE_MATCH_2}, ${sign})\n")
    else()
        message(FATAL_ERROR "Missing layout for ${name} in ${dir}/target_layout.s")
    endif()
endforeach()

# 基础对齐来自目标 stddef.h，编译器的最大对齐还会随指令集选项改变。
if(NOT assembly MATCHES "TTC_FEATURES\\((Little|Big|Pdp), ([0-9]+), ([0-9]+)\\)")
    message(FATAL_ERROR "Missing target features in ${dir}/target_layout.s")
endif()
set(features "// target_features.def (generated). Sizes and alignments are in target bytes.
TTC_BYTE_ORDER(${CMAKE_MATCH_1})
TTC_TARGET_FEATURE(bits_per_byte, ${bits_per_byte})
TTC_TARGET_FEATURE(pointer_size, ${pointer_size})
TTC_TARGET_FEATURE(pointer_alignment, ${pointer_alignment})
TTC_TARGET_FEATURE(pointer_bits, ${pointer_bits})
TTC_TARGET_FEATURE(max_fundamental_alignment, ${CMAKE_MATCH_2})
TTC_TARGET_FEATURE(biggest_alignment, ${CMAKE_MATCH_3})
")

string(REGEX MATCHALL "TTC_ALIAS\\([a-z0-9_]+, [0-9]+\\)" entries "${assembly}")
if(NOT entries)
    message(FATAL_ERROR "Missing target aliases in ${dir}/target_layout.s")
endif()
set(aliases "// target_alias.def (generated). C typedef, TTC alias, underlying BuiltinType.\n")
foreach(entry IN LISTS entries)
    if(NOT entry MATCHES "TTC_ALIAS\\(([a-z0-9_]+)_t, ([0-9]+)\\)")
        message(FATAL_ERROR "Invalid target alias: ${entry}")
    endif()
    set(base "${CMAKE_MATCH_1}")
    list(GET names "${CMAKE_MATCH_2}" native)
    string(APPEND aliases "TTC_TYPE_ALIAS(${base}_t, ${base}_type, ${native})\n")
endforeach()

# 所有标记解析成功后再更新，编译失败时保留上一次的结果。
file(WRITE "${OUTPUT}" "${result}")
file(WRITE "${output_dir}/target_alias.def" "${aliases}")
file(WRITE "${output_dir}/target_features.def" "${features}")
