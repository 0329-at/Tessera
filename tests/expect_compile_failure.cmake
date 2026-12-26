execute_process(
    COMMAND "${COMPILER}" -std=c++26 -freflection -I${INCLUDE_DIR} -fsyntax-only "${SOURCE}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(result EQUAL 0)
    message(FATAL_ERROR "Expected compilation to reject ${SOURCE}")
endif()
string(FIND "${errors}" "${EXPECTED}" match)
if(match EQUAL -1)
    message(FATAL_ERROR "Compilation failed for an unexpected reason\n${errors}")
endif()
