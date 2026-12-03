protobuf_generate_cpp_dccl(PROTO_SRCS PROTO_HDRS benchmark.proto)

add_executable(goby_benchmark_log_generator generate_log.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_link_libraries(goby_benchmark_log_generator goby)

if(Python3_Interpreter_FOUND)
  add_test(NAME goby_test_log_convert_benchmark
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/log_convert_benchmark.py smoke
            --generator $<TARGET_FILE:goby_benchmark_log_generator>
            --goby $<TARGET_FILE:goby_tool>
            --work-dir ${CMAKE_CURRENT_BINARY_DIR}/smoke)
endif()
