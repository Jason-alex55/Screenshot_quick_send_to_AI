cmake_minimum_required(VERSION 3.22)
project(AIShotOffline LANGUAGES CXX)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets Test)

# Standalone target. The shipping application has no dependency on Qt Test.
set(APP "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
add_executable(AIShotOffline delivery.cpp
    "${APP}/ai/aideliverybar.cpp" "${APP}/ai/aideliverybar.h")
target_include_directories(AIShotOffline PRIVATE "${APP}")
target_compile_features(AIShotOffline PRIVATE cxx_std_20)
target_link_libraries(AIShotOffline PRIVATE Qt6::Widgets Qt6::Test)
if(MSVC)
    target_compile_options(AIShotOffline PRIVATE /utf-8 /permissive-)
endif()
