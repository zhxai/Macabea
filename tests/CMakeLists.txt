# Unit tests for the Macabea core and app modules.
enable_testing()

set(MACABEA_TEST_OUT "${CMAKE_BINARY_DIR}/tests")

function(macabea_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE macabea_lib)
  target_compile_options(${name} PRIVATE -finput-charset=UTF-8 -fexec-charset=UTF-8)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MACABEA_TEST_OUT}")
  add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endfunction()

macabea_test(markdown_tests markdown_tests.cpp test_util.cpp)
macabea_test(rest_tests rest_tests.cpp test_util.cpp)
macabea_test(scribble_tests scribble_tests.cpp test_util.cpp)
macabea_test(asciidoc_tests asciidoc_tests.cpp test_util.cpp)
macabea_test(format_tests format_tests.cpp test_util.cpp)
macabea_test(math_tests math_tests.cpp test_util.cpp)
macabea_test(i18n_tests i18n_tests.cpp test_util.cpp)
macabea_test(pyg_tests pyg_tests.cpp)
macabea_test(images_tests images_tests.cpp)
macabea_test(layout_tests layout_tests.cpp test_util.cpp)
