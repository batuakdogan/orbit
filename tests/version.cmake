execute_process(
  COMMAND "${ORBIT}" --version
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE error)

if(NOT status STREQUAL "0" OR NOT output STREQUAL "orbit ${VERSION}\n" OR NOT error STREQUAL "")
  message(FATAL_ERROR "Unexpected --version result: status=${status}, stdout='${output}', stderr='${error}'")
endif()
