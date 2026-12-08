cmake_minimum_required(VERSION 3.22.1)
project(scionlzbitmap C)

add_library(scionlzbitmap SHARED lzbitmap_jni.c libzbitmap.c)
target_compile_features(scionlzbitmap PRIVATE c_std_11)
target_compile_options(scionlzbitmap PRIVATE -Wall -Wextra -fstack-protector-strong)
target_link_libraries(scionlzbitmap log)
