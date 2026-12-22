cmake_minimum_required(VERSION 3.15)
project(sqlite_cpp_consumer LANGUAGES CXX)

if(SQLITE_CPP_SOURCE_DIR)
    add_subdirectory("${SQLITE_CPP_SOURCE_DIR}" sqlite_cpp)
else()
    find_package(sqlite_cpp 0.1 CONFIG REQUIRED)
endif()

add_executable(consumer main.cpp query.cpp)
target_link_libraries(consumer PRIVATE sqlite_cpp::sqlite_cpp)

enable_testing()
add_test(NAME consumer COMMAND consumer)
