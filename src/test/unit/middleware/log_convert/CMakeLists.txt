protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS test.proto)

add_executable(goby_test_middleware_log_convert test.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_link_libraries(goby_test_middleware_log_convert goby)
if(enable_netcdf)
  target_link_libraries(goby_test_middleware_log_convert ${NETCDF_LIBRARIES})
endif()

# runs 'goby log convert' and 'goby log summary' on logs it writes
if(build_apps)
  add_test(NAME goby_test_middleware_log_convert
    COMMAND ${goby_BIN_DIR}/goby_test_middleware_log_convert ${goby_BIN_DIR})
  set_tests_properties(goby_test_middleware_log_convert PROPERTIES TIMEOUT 120)
endif()
