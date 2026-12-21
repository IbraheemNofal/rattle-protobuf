cmake_minimum_required(VERSION 3.16)
project(pbwire_bench C CXX)

# Expects -DCMAKE_PREFIX_PATH=<deps/install> and -DPROTOBUF_SRC=<protobuf source>
# (run_bench.sh / build.sh set both).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 11)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
option(PBWIRE_NATIVE "compile with -march=native" ON)
if(PBWIRE_NATIVE)
  add_compile_options(-march=native)
endif()

find_package(protobuf CONFIG REQUIRED)
find_package(utf8_range CONFIG REQUIRED)

set(GEN ${CMAKE_BINARY_DIR}/gen)
set(PROTOC $<TARGET_FILE:protobuf::protoc>)
get_filename_component(PROTOC_DIR ${protobuf_DIR}/../../../bin ABSOLUTE)
add_custom_command(
  OUTPUT ${GEN}/bench.pb.cc ${GEN}/bench.pb.h ${GEN}/bench.upb.h ${GEN}/bench.upb.c
         ${GEN}/bench.upb_minitable.h ${GEN}/bench.upb_minitable.c
  COMMAND ${CMAKE_COMMAND} -E make_directory ${GEN}
  COMMAND ${PROTOC_DIR}/protoc -I${CMAKE_SOURCE_DIR}/proto --cpp_out=${GEN}
          --plugin=protoc-gen-upb=${PROTOC_DIR}/protoc-gen-upb --upb_out=${GEN}
          --plugin=protoc-gen-upb_minitable=${PROTOC_DIR}/protoc-gen-upb_minitable
          --upb_minitable_out=${GEN}
          ${CMAKE_SOURCE_DIR}/proto/bench.proto
  DEPENDS ${CMAKE_SOURCE_DIR}/proto/bench.proto)

# Reference walker (plain C, no dependencies)
add_executable(pbwire_ref ref/pbwire_ref.c)

# Google protobuf C++
add_executable(bench_cpp cpp/bench_cpp.cc ${GEN}/bench.pb.cc)
target_include_directories(bench_cpp PRIVATE ${GEN} cpp)
target_link_libraries(bench_cpp PRIVATE protobuf::libprotobuf)

# upb. Headers come from the protobuf source tree: the cmake install of 27.x
# omits upb/wire/internal/reader.h, which upb/wire/reader.h includes.
add_executable(bench_upb upb/bench_upb.c ${GEN}/bench.upb_minitable.c)
target_include_directories(bench_upb BEFORE PRIVATE ${GEN} ${PROTOBUF_SRC}
                           ${PROTOBUF_SRC}/third_party/utf8_range)
target_link_libraries(bench_upb PRIVATE protobuf::libupb utf8_range::utf8_range)

# Differential fuzzer: reference vs CodedInputStream (strict + Google semantics)
# vs upb wire reader.
add_executable(diff_fuzz fuzz/diff_fuzz.cc upb/upb_walk.c)
target_include_directories(diff_fuzz PRIVATE cpp ref ${PROTOBUF_SRC})
target_link_libraries(diff_fuzz PRIVATE protobuf::libprotobuf protobuf::libupb
                      utf8_range::utf8_range)

# Coverage-guided fuzzing (configure a separate build dir with CXX=clang++).
option(PBWIRE_LIBFUZZER "build the libFuzzer target lf_diff (requires clang)" OFF)
if(PBWIRE_LIBFUZZER)
  add_executable(lf_diff fuzz/libfuzzer_diff.cc)
  target_include_directories(lf_diff PRIVATE cpp ref)
  target_compile_options(lf_diff PRIVATE -O1 -g -fsanitize=fuzzer,address,undefined
                         -fno-sanitize-recover=all)
  target_link_options(lf_diff PRIVATE -fsanitize=fuzzer,address,undefined)
  target_link_libraries(lf_diff PRIVATE protobuf::libprotobuf)
endif()

# Example extra decoder (stand-in for the Rattle decoder; see examples/).
add_executable(fast_walk examples/fast_walk.c)
