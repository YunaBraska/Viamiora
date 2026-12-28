cmake_minimum_required(VERSION 3.24)
project(ListingCapture LANGUAGES CXX)

# Only this test project adds the driver. Store and direct builds never link it.
add_subdirectory(../.. product)
target_sources(viamiora PRIVATE Capture.cpp)
