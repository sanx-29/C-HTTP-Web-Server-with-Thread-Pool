cmake_minimum_required(VERSION 3.20)

project(http_server
    LANGUAGES CXX
    VERSION 0.1.0
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HTTP_SERVER_ENABLE_LTO "Enable link time optimization" ON)

if(HTTP_SERVER_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported OUTPUT ipo_output)
    if(ipo_supported)
        message(STATUS "IPO/LTO enabled")
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    else()
        message(WARNING "IPO/LTO disabled: ${ipo_output}")
    endif()
endif()

add_library(http_server_lib
    src/thread_pool.cpp
    src/http_server.cpp
)

target_include_directories(http_server_lib
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(WIN32)
    target_link_libraries(http_server_lib
        PRIVATE
            ws2_32
    )
endif()

add_executable(http_server_app
    src/main.cpp
)

target_link_libraries(http_server_app PRIVATE http_server_lib)

set_target_properties(http_server_app PROPERTIES
    OUTPUT_NAME http_server
)

