# ctest: the committed checklist equals what the tool prints from the tables in code.
execute_process(COMMAND ${TOOL} OUTPUT_VARIABLE generated RESULT_VARIABLE code)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "checklist tool failed: ${code}")
endif()
file(READ ${DOC} committed)
if(NOT generated STREQUAL committed)
  message(FATAL_ERROR "${DOC} is stale: run scripts/gen_standard_checklist.sh")
endif()
