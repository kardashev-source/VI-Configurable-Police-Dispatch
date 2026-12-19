cmake_minimum_required(VERSION 3.24)
project(PoliceResponseTimeVISE LANGUAGES CXX)

if(NOT DEFINED VISE_SDK_ROOT)
    message(FATAL_ERROR "Set VISE_SDK_ROOT to the extracted VISE SDK folder")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${VISE_SDK_ROOT}")
find_package(VISE 0.1 CONFIG REQUIRED)

add_library(police_response_time MODULE src/plugin.cpp)
target_link_libraries(police_response_time PRIVATE vise::sdk_cpp)
target_compile_features(police_response_time PRIVATE cxx_std_20)
target_compile_definitions(police_response_time PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
set_target_properties(police_response_time PROPERTIES
    PREFIX ""
    SUFFIX ".asi"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules"
)
if(MSVC)
    target_compile_options(police_response_time PRIVATE /W4 /permissive- /EHsc)
endif()
