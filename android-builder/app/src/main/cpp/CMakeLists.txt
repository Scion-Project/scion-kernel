cmake_minimum_required(VERSION 3.22.1)
project(scionbuilder C)

# The LZBITMAP decoder (Corellium's port of eafer/libzbitmap) and its JNI bridge.
add_library(scionlzbitmap SHARED lzbitmap_jni.c libzbitmap.c)
target_compile_features(scionlzbitmap PRIVATE c_std_11)
target_compile_options(scionlzbitmap PRIVATE -Wall -Wextra -fstack-protector-strong)
target_link_libraries(scionlzbitmap log)

# The vendored LZFSE decoder (BSD-3, decode path only) and its JNI bridge, for
# the UDIF donor images of the IPSW recipe.
add_library(scionlzfse SHARED
    lzfse_jni.c
    lzfse/lzfse_fse.c
    lzfse/lzfse_decode.c
    lzfse/lzfse_decode_base.c
    lzfse/lzvn_decode_base.c)
target_include_directories(scionlzfse PRIVATE lzfse)
target_compile_features(scionlzfse PRIVATE c_std_11)
target_compile_options(scionlzfse PRIVATE -Wall -Wextra -fstack-protector-strong)
target_link_libraries(scionlzfse log)
