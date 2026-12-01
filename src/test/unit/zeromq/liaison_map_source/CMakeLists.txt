protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS test.proto)

add_executable(goby_test_liaison_map_source liaison_map_source.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_include_directories(goby_test_liaison_map_source PRIVATE ${goby_SRC_DIR}/apps/zeromq/liaison)
target_link_libraries(goby_test_liaison_map_source goby_liaison_core)
add_test(goby_test_liaison_map_source ${goby_BIN_DIR}/goby_test_liaison_map_source)
