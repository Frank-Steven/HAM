cmake_minimum_required(VERSION 3.20)
project(hamc CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(hamc
  src/main.cpp
  src/lexer.cpp
  src/parser.cpp
  src/dump.cpp
  src/eval.cpp
  src/ir.cpp
)

target_include_directories(hamc PRIVATE src)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(hamc PRIVATE -Wall -Wextra)
endif()

# 防回归测试：tests/<mode>/*.ham 与同名 golden 文件成对
# 新增用例只需放入对应目录，无需修改本文件（CONFIGURE_DEPENDS 自动发现）
enable_testing()
find_program(BASH_PROGRAM bash)
if(BASH_PROGRAM)
  foreach(mode eval ast tokens ir run error)
    file(GLOB cases CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/${mode}/*.ham")
    foreach(case_file ${cases})
      get_filename_component(case_name "${case_file}" NAME_WE)
      add_test(
        NAME "${mode}/${case_name}"
        COMMAND "${BASH_PROGRAM}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_case.sh"
                "$<TARGET_FILE:hamc>" "${mode}" "${case_file}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/${mode}/${case_name}.golden")
    endforeach()
  endforeach()
endif()
