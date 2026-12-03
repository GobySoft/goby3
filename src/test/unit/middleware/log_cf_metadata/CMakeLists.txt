set(TEST_PROTOS test.proto)
if(DCCL_HAS_UDUNITS)
  set(TEST_PROTOS ${TEST_PROTOS} test_udunits.proto)
  add_definitions(-DDCCL_HAS_UDUNITS)
endif()

protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS ${TEST_PROTOS})
add_executable(goby_test_middleware_log_cf_metadata test.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_link_libraries(goby_test_middleware_log_cf_metadata goby)

add_test(goby_test_middleware_log_cf_metadata ${goby_BIN_DIR}/goby_test_middleware_log_cf_metadata)
