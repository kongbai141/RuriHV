cmake_minimum_required(VERSION 3.22.1)
project(rurihv_jni LANGUAGES CXX)

add_library(rurihv_bridge SHARED IMPORTED)
set_target_properties(
    rurihv_bridge
    PROPERTIES
    IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/${ANDROID_ABI}/librurihv_bridge.so"
    IMPORTED_NO_SONAME TRUE
)

add_library(rurihv_jni SHARED rurihv_jni.cpp)
target_link_options(rurihv_jni PRIVATE "-Wl,-z,max-page-size=16384")

target_link_libraries(
    rurihv_jni
    PRIVATE
    rurihv_bridge
    log
)
