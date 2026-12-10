file(REMOVE output.bin)
file(WRITE input.bin "arbitrary SDK bytes\n")
execute_process(COMMAND "${CLI}" --accept input.bin output.bin COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files input.bin output.bin COMMAND_ERROR_IS_FATAL ANY)
