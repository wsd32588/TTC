# TTC 的 -S 写到标准输出。失败时禁止把部分汇编作为下一次构建的输入。
execute_process(COMMAND "${TTC}" -S "${SOURCE}" OUTPUT_FILE "${OUTPUT}.tmp"
                COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
