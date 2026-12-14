# Each run owns this case directory; remove only prior synthetic fixtures so a
# repeated CTest invocation cannot accidentally pass against an earlier cache.
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
execute_process(COMMAND "${TEST}" "${CASE}" "${WORK}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Model resolver case ${CASE} failed: ${result}")
endif()
