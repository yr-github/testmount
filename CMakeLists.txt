cmake_minimum_required(VERSION 3.10)
project(cifs_mount_test VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(cifs_mount_test src/main.cpp)

install(TARGETS cifs_mount_test RUNTIME DESTINATION bin)
