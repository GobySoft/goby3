protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS test.proto)
add_executable(goby_test_middleware_log_columnar test.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_link_libraries(goby_test_middleware_log_columnar goby)

add_test(goby_test_middleware_log_columnar ${goby_BIN_DIR}/goby_test_middleware_log_columnar)
