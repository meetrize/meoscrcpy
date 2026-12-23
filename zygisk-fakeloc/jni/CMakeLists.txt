cmake_minimum_required(VERSION 3.22)
project(fakeloc CXX)

set(CMAKE_CXX_STANDARD 20)

add_library(fakeloc SHARED entry.cpp)
target_include_directories(fakeloc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${ZYGISK_DIR}                       # zygisk/api.hpp
    ${LS_PLANT_DIR}/lsplant/src/main/jni/include   # lsplant.hpp
    ${DOBBY_DIR}/include)               # dobby.h

# LSPlant (static) and Dobby (static) must be built first (see build.sh).
target_link_libraries(fakeloc PRIVATE
    lsplant_static
    dobby
    log
    dl)
