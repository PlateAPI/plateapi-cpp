cmake_minimum_required(VERSION 3.14)
project(plateapi VERSION 0.1.0 LANGUAGES CXX)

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
