# execute_process distinguishes signal termination from an explicit exit 134.
execute_process(
    COMMAND "${PROBE}"
    RESULT_VARIABLE result
    OUTPUT_QUIET
    ERROR_VARIABLE stderr
)

if(NOT result STREQUAL "Subprocess aborted" OR
   NOT stderr MATCHES "Assertion [^\r\n]*false && \"wengine assert probe: intentional failure\"")
    message("${stderr}")
    message(FATAL_ERROR
        "assert_probe: expected SIGABRT and the intentional assertion\nprocess result: ${result}")
endif()

message("assert_probe: OK - probe hit the intentional assertion and received SIGABRT")
