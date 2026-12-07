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
)

target_include_directories(hamc PRIVATE src)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(hamc PRIVATE -Wall -Wextra)
endif()
