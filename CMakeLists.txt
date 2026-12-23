cmake_minimum_required(VERSION 3.15)
project(sqlite.hpp VERSION 0.3.0 DESCRIPTION "A header-only C++17 wrapper for SQLite" LANGUAGES CXX)

set(sqlite_hpp_top_level OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(sqlite_hpp_top_level ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()

option(SQLITE_HPP_BUILD_EXAMPLES "Build the runnable examples" ${sqlite_hpp_top_level})
option(SQLITE_HPP_BUILD_BENCHMARKS "Build the SQLite comparison benchmark" OFF)
option(SQLITE_HPP_INSTALL "Install the header and CMake package" ${sqlite_hpp_top_level})

set(sqlite_hpp_min_sqlite 3.8.7)
find_package(SQLite3 ${sqlite_hpp_min_sqlite} REQUIRED)
find_package(Threads REQUIRED)

add_library(sqlite.hpp INTERFACE)
add_library(sqlite.hpp::sqlite.hpp ALIAS sqlite.hpp)
target_compile_features(sqlite.hpp INTERFACE cxx_std_17)
target_link_libraries(sqlite.hpp INTERFACE SQLite::SQLite3 Threads::Threads)
target_include_directories(sqlite.hpp INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
)

if(SQLITE_HPP_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)
    set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/sqlite.hpp")
    target_include_directories(sqlite.hpp INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

    install(TARGETS sqlite.hpp EXPORT sqlite.hppTargets)
    install(FILES include/sqlite.hpp DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(EXPORT sqlite.hppTargets NAMESPACE sqlite.hpp:: DESTINATION "${package_dir}")

    configure_package_config_file(cmake/sqlite.hppConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/sqlite.hppConfig.cmake"
        INSTALL_DESTINATION "${package_dir}"
    )
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/sqlite.hppConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion
        ARCH_INDEPENDENT
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/sqlite.hppConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/sqlite.hppConfigVersion.cmake"
        DESTINATION "${package_dir}"
    )
endif()

if(SQLITE_HPP_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(SQLITE_HPP_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

if(sqlite_hpp_top_level AND BUILD_TESTING)
    add_subdirectory(tests)
endif()
