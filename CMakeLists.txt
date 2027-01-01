cmake_minimum_required(VERSION 3.20)
project(Macabea VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(NOT DEFINED MACABEA_UCRT_ROOT)
  if(EXISTS "C:/msys2/ucrt64")
    set(MACABEA_UCRT_ROOT "C:/msys2/ucrt64")
  else()
    set(MACABEA_UCRT_ROOT "$ENV{MSYSTEM_PREFIX}")
  endif()
endif()
message(STATUS "Macabea using UCRT64 prefix: ${MACABEA_UCRT_ROOT}")

set(MACABEA_WARNINGS -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function)
if(MINGW)
  set(MACABEA_WARNINGS ${MACABEA_WARNINGS} -Wno-cast-function-type -Wno-format)
endif()

file(GLOB_RECURSE MACABEA_ALL_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/*.cpp")
list(REMOVE_ITEM MACABEA_ALL_SOURCES "${CMAKE_SOURCE_DIR}/src/main.cpp")

add_library(macabea_lib STATIC ${MACABEA_ALL_SOURCES})
target_include_directories(macabea_lib PUBLIC
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_SOURCE_DIR}/third_party/ratex/include"
  "${MACABEA_UCRT_ROOT}/include"
  "${MACABEA_UCRT_ROOT}/include/freetype2"
)
target_compile_definitions(macabea_lib PUBLIC
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
  MACABEA_VERSION="${PROJECT_VERSION}"
)
target_compile_options(macabea_lib PRIVATE ${MACABEA_WARNINGS} -finput-charset=UTF-8 -fexec-charset=UTF-8)
target_link_directories(macabea_lib PUBLIC "${MACABEA_UCRT_ROOT}/lib")
target_link_libraries(macabea_lib PUBLIC
  fltk fltk_images freetype pcre2-8 gdiplus msimg32
  comctl32 comdlg32 gdi32 ole32 uuid ws2_32 imm32 shell32 shlwapi advapi32 winmm dwmapi
)

add_executable(Macabea WIN32 "${CMAKE_SOURCE_DIR}/src/main.cpp")
target_link_libraries(Macabea PRIVATE macabea_lib)
target_compile_options(Macabea PRIVATE ${MACABEA_WARNINGS} -finput-charset=UTF-8 -fexec-charset=UTF-8)

# Stage the runtime beside the executable so it can be launched directly.
add_custom_command(TARGET Macabea POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_SOURCE_DIR}/resources" "$<TARGET_FILE_DIR:Macabea>/resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_SOURCE_DIR}/third_party/ratex/ratex_ffi.dll" "$<TARGET_FILE_DIR:Macabea>/ratex_ffi.dll"
  COMMENT "Staging Macabea runtime resources"
)

if(EXISTS "${CMAKE_SOURCE_DIR}/tests/CMakeLists.txt")
  add_subdirectory(tests)
endif()
