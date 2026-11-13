cmake_minimum_required(VERSION 3.14)
project(plateapi VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(json)

find_package(CURL REQUIRED)

add_library(plateapi src/client.cpp)
target_include_directories(plateapi PUBLIC include)
target_link_libraries(plateapi PUBLIC CURL::libcurl nlohmann_json::nlohmann_json)

option(PLATEAPI_BUILD_EXAMPLES "Build example programs" OFF)
if(PLATEAPI_BUILD_EXAMPLES)
    add_executable(example_lookup examples/lookup.cpp)
    target_link_libraries(example_lookup PRIVATE plateapi)
endif()

option(PLATEAPI_BUILD_TESTS "Build the offline test binary (POSIX only)" OFF)
if(PLATEAPI_BUILD_TESTS)
    find_package(Threads REQUIRED)
    enable_testing()
    add_executable(plateapi_tests tests/test_main.cpp)
    target_link_libraries(plateapi_tests PRIVATE plateapi nlohmann_json::nlohmann_json Threads::Threads)
    add_test(NAME plateapi_tests COMMAND plateapi_tests)
endif()
