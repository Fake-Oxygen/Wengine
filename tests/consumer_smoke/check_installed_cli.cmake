execute_process(
    COMMAND "${CLI}" ohm 12V 3A
    RESULT_VARIABLE status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)

if(NOT status STREQUAL "0" OR NOT output MATCHES "(^|\n)R = 4 Ohm(\r?\n|$)")
    message(FATAL_ERROR
        "${CLI} ohm 12V 3A: expected exit 0 and 'R = 4 Ohm'; got exit ${status}\n"
        "stdout:\n${output}\nstderr:\n${error}")
endif()
