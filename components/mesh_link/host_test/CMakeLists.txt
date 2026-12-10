cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# 2026-12-10: AddressSanitizer + UBSan for this suite only (the decoder fuzz
# in test_fuzz.c feeds the pure decoders exact-size heap copies of mutated
# frames, so an out-of-bounds read is a report, not silence).
idf_build_set_property(COMPILE_OPTIONS "-fsanitize=address,undefined"
                       "-fno-sanitize-recover=undefined" "-fno-omit-frame-pointer" APPEND)
idf_build_set_property(LINK_OPTIONS "-fsanitize=address,undefined" APPEND)
project(mesh_link_host_test)
