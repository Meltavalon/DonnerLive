execute_process(COMMAND "${HOST}" --verify-vst3-module "${PLUGIN}" "${REPORT}"
    RESULT_VARIABLE result TIMEOUT 30)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "VST3 verification failed (${result})")
endif()

file(READ "${REPORT}" report)
foreach(expected "initialSample=\"0.125\"" "restoredSample=\"0.0625\"" "latencySamples=\"16\"" "editor=\"1\"")
    string(FIND "${report}" "${expected}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "Missing ${expected} in the VST3 verification report\n${report}")
    endif()
endforeach()
