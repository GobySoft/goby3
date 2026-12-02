protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS test.proto pressure.proto)

add_executable(goby_test_middleware_log test.cpp  ${PROTO_SRCS} ${PROTO_HDRS})
target_link_libraries(goby_test_middleware_log goby)

add_test(goby_test_middleware_log ${goby_BIN_DIR}/goby_test_middleware_log)

set_tests_properties(goby_test_middleware_log PROPERTIES TIMEOUT 120)
