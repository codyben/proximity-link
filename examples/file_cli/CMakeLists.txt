cmake_minimum_required(VERSION 3.24)
project(ProximityLinkFileCLI LANGUAGES CXX)
find_package(ProximityLink 0.2 REQUIRED CONFIG)
add_executable(pl_file main.cpp)
target_compile_features(pl_file PRIVATE cxx_std_20)
target_link_libraries(pl_file PRIVATE ProximityLink::core)
enable_testing()
add_test(NAME installed_file_cli COMMAND "${CMAKE_COMMAND}" "-DCLI=$<TARGET_FILE:pl_file>"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake")
