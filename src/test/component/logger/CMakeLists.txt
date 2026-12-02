add_test(NAME goby_test_zeromq_logger_secondary_logs
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/secondary_logs.sh ${goby_BIN_DIR}/goby
  ${CMAKE_CURRENT_SOURCE_DIR}/secondary_logs.pb.cfg)
set_tests_properties(goby_test_zeromq_logger_secondary_logs PROPERTIES
  TIMEOUT 90 ENVIRONMENT "PATH=${goby_BIN_DIR}:$ENV{PATH}")
