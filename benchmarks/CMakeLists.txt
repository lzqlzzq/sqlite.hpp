add_executable(sqlite_hpp_benchmark benchmark.cpp)
target_link_libraries(sqlite_hpp_benchmark PRIVATE sqlite.hpp::sqlite.hpp)

if(sqlite_hpp_top_level AND BUILD_TESTING)
    foreach(api IN ITEMS native hpp)
        foreach(workload IN ITEMS insert lookup stream collect)
            add_test(NAME benchmark.${api}.${workload}
                COMMAND sqlite_hpp_benchmark ${api} ${workload} 257)
        endforeach()
    endforeach()
endif()
