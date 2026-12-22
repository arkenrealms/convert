include_guard(GLOBAL)
# Optional fourth argument: seconds allowed for each stage (default 30).
function(arken_add_rooted_mcp_proof name server fixtures)
 set(stage 30)
 if(ARGC GREATER 3)
  set(stage "${ARGV3}")
 endif()
 math(EXPR total "${stage}*3")
 configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tests/rooted_stdio.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/${name}-stdio.cmake" COPYONLY)
 add_test(NAME ${name}.Stdio COMMAND ${CMAKE_COMMAND}
  "-DSERVER=$<TARGET_FILE:${server}>" "-DFIXTURES=$<TARGET_FILE:${fixtures}>"
  "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/stdio-proof" "-DSTAGE_SECONDS=${stage}" -P "${CMAKE_CURRENT_BINARY_DIR}/${name}-stdio.cmake")
 set_tests_properties(${name}.Stdio PROPERTIES TIMEOUT ${total})
endfunction()
