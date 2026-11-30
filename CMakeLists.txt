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

set(RS41_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/src)

function(rs41_link_fs tgt)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(${tgt} PRIVATE stdc++fs)
  endif()
endfunction()

add_executable(rs41_analyzer src/rs41_analyzer.cpp)
target_include_directories(rs41_analyzer PRIVATE ${RS41_INCLUDE})
rs41_link_fs(rs41_analyzer)

add_executable(rs41_receiver src/rs41_receiver.cpp)
target_include_directories(rs41_receiver PRIVATE ${RS41_INCLUDE})
rs41_link_fs(rs41_receiver)

if(UNIX)
  add_executable(rs41_receiver_pi src/rs41_receiver_pi.cpp)
  target_include_directories(rs41_receiver_pi PRIVATE ${RS41_INCLUDE})
  rs41_link_fs(rs41_receiver_pi)
endif()

add_executable(rs41_iqdec src/rs41_iqdec.cpp)
target_include_directories(rs41_iqdec PRIVATE ${RS41_INCLUDE})

# 스펙트럼 스캐너 (400–406 MHz 평균 FFT + 피크 검출). 수신 데몬이 airspy_rx 를 멈춘 뒤 호출한다.
add_executable(rs41_scan src/rs41_scan.cpp)
target_include_directories(rs41_scan PRIVATE ${RS41_INCLUDE})

add_executable(rs41_web src/rs41_web.cpp)
target_include_directories(rs41_web PRIVATE ${RS41_INCLUDE} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
rs41_link_fs(rs41_web)
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(rs41_web PRIVATE Threads::Threads)
endif()

add_executable(test_eg_xdata tests/test_eg_xdata.cpp)
target_include_directories(test_eg_xdata PRIVATE ${RS41_INCLUDE})

if(UNIX)
  add_executable(test_xdata_stale tests/test_xdata_stale.cpp)
  target_include_directories(test_xdata_stale PRIVATE ${RS41_INCLUDE})
endif()

add_executable(test_flight tests/test_flight.cpp)
target_include_directories(test_flight PRIVATE ${RS41_INCLUDE})

if(UNIX)
  add_executable(test_gruan tests/test_gruan.cpp)
  target_include_directories(test_gruan PRIVATE ${RS41_INCLUDE})
endif()

add_executable(test_iqdec tests/test_iqdec.cpp)
target_include_directories(test_iqdec PRIVATE ${RS41_INCLUDE})

add_executable(test_spectrum tests/test_spectrum.cpp)
target_include_directories(test_spectrum PRIVATE ${RS41_INCLUDE})

add_executable(gen_rs41_iq tests/gen_rs41_iq.cpp)
add_executable(gen_wideband_iq tests/gen_wideband_iq.cpp)

set(RS41_INSTALL_TARGETS rs41_analyzer rs41_receiver rs41_web rs41_iqdec rs41_scan)
if(UNIX)
  list(APPEND RS41_INSTALL_TARGETS rs41_receiver_pi)
endif()
install(TARGETS ${RS41_INSTALL_TARGETS} RUNTIME DESTINATION bin)
install(DIRECTORY web/ DESTINATION share/rs41-tools/web)
install(DIRECTORY samples/ DESTINATION share/rs41-tools/samples)
