protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS test.proto test_udunits.proto)
add_executable(goby_test_middleware_log_cf_metadata test.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_link_libraries(goby_test_middleware_log_cf_metadata goby)

add_test(goby_test_middleware_log_cf_metadata ${goby_BIN_DIR}/goby_test_middleware_log_cf_metadata)
