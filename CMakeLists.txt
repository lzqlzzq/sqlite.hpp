cmake_minimum_required(VERSION 3.15)
project(sqlite_cpp VERSION 0.1.0 DESCRIPTION "A header-only C++17 wrapper for SQLite" LANGUAGES CXX)

set(sqlite_cpp_top_level OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(sqlite_cpp_top_level ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()

option(SQLITE_CPP_BUILD_EXAMPLES "Build the runnable examples" ${sqlite_cpp_top_level})
option(SQLITE_CPP_INSTALL "Install the header and CMake package" ${sqlite_cpp_top_level})

set(sqlite_cpp_min_sqlite 3.8.7)
find_package(SQLite3 ${sqlite_cpp_min_sqlite} REQUIRED)
find_package(Threads REQUIRED)

add_library(sqlite_cpp INTERFACE)
add_library(sqlite_cpp::sqlite_cpp ALIAS sqlite_cpp)
target_compile_features(sqlite_cpp INTERFACE cxx_std_17)
target_link_libraries(sqlite_cpp INTERFACE SQLite::SQLite3 Threads::Threads)
target_include_directories(sqlite_cpp INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
)

if(SQLITE_CPP_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)
    set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/sqlite_cpp")
    target_include_directories(sqlite_cpp INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

    install(TARGETS sqlite_cpp EXPORT sqlite_cppTargets)
    install(FILES include/sqlite_cpp/database.hpp DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sqlite_cpp")
    install(EXPORT sqlite_cppTargets NAMESPACE sqlite_cpp:: DESTINATION "${package_dir}")

    configure_package_config_file(cmake/sqlite_cppConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/sqlite_cppConfig.cmake"
        INSTALL_DESTINATION "${package_dir}"
    )
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/sqlite_cppConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion
        ARCH_INDEPENDENT
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/sqlite_cppConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/sqlite_cppConfigVersion.cmake"
        DESTINATION "${package_dir}"
    )
endif()

if(SQLITE_CPP_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(sqlite_cpp_top_level AND BUILD_TESTING)
    add_subdirectory(tests)
endif()
