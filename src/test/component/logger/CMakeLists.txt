add_test(NAME goby_test_zeromq_logger_secondary_logs
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/secondary_logs.sh ${goby_BIN_DIR}/goby
  ${CMAKE_CURRENT_SOURCE_DIR}/secondary_logs.pb.cfg)
set_tests_properties(goby_test_zeromq_logger_secondary_logs PROPERTIES
  TIMEOUT 90 ENVIRONMENT "PATH=${goby_BIN_DIR}:$ENV{PATH}")

add_test(NAME goby_test_zeromq_logger_rules
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/rules.sh ${goby_BIN_DIR}/goby
  ${CMAKE_CURRENT_SOURCE_DIR}/rules.pb.cfg)
set_tests_properties(goby_test_zeromq_logger_rules PROPERTIES
  TIMEOUT 90 ENVIRONMENT "PATH=${goby_BIN_DIR}:$ENV{PATH}")

add_test(NAME goby_test_zeromq_playback
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/playback.sh ${goby_BIN_DIR}/goby
  ${CMAKE_CURRENT_SOURCE_DIR}/playback.pb.cfg)
set_tests_properties(goby_test_zeromq_playback PROPERTIES
  TIMEOUT 90 ENVIRONMENT "PATH=${goby_BIN_DIR}:$ENV{PATH}")
