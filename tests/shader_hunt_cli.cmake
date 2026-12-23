# a few shaders that work, then mistakes put in on purpose
file(REMOVE_RECURSE hunt)
function(expect code text)
  execute_process(COMMAND ${TOOL} hunt/${ARGN} --workers 2
    RESULT_VARIABLE got OUTPUT_VARIABLE out ERROR_VARIABLE out)
  string(FIND "${out}" "${text}" found)
  if(NOT got STREQUAL code OR found EQUAL -1)
    message(SEND_ERROR "expected ${code} and \"${text}\" but got ${got}: ${ARGN}\n${out}")
  endif()
endfunction()

expect(0 "4 shaders" clean --count 4)
expect(0 "carrying on from seed 4" clean --count 1)
expect(1 "wrong answers" wrong --count 1 --plant wrong)
expect(1 "crashed" crash --count 1 --plant crash)
file(GLOB found hunt/wrong/findings/*/README.md)
if(NOT found)
  message(SEND_ERROR "the planted mistake wasn't saved")
endif()
