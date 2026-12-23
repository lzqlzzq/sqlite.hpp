cmake_minimum_required(VERSION 3.15)
project(sqlite_hpp_consumer LANGUAGES CXX)

if(SQLITE_HPP_SOURCE_DIR)
    add_subdirectory("${SQLITE_HPP_SOURCE_DIR}" sqlite.hpp)
else()
    find_package(sqlite.hpp 0.3 CONFIG REQUIRED)
endif()

add_executable(consumer main.cpp query.cpp)
target_link_libraries(consumer PRIVATE sqlite.hpp::sqlite.hpp)

enable_testing()
add_test(NAME consumer COMMAND consumer)
