cmake_minimum_required(VERSION 3.10)
project(rs41-tools LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/utf-8 /W3)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES NOMINMAX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
  add_compile_definitions(_USE_MATH_DEFINES)
endif()

add_executable(rs41_analyzer
  src/rs41_analyzer.cpp
)
target_include_directories(rs41_analyzer PRIVATE src)

add_executable(rs41_receiver
  src/rs41_receiver.cpp
)
target_include_directories(rs41_receiver PRIVATE src)

# libstdc++fs 는 GCC 8 이하에서만 필요할 수 있다.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
  target_link_libraries(rs41_analyzer PRIVATE stdc++fs)
  target_link_libraries(rs41_receiver PRIVATE stdc++fs)
endif()

install(TARGETS rs41_analyzer rs41_receiver RUNTIME DESTINATION bin)
