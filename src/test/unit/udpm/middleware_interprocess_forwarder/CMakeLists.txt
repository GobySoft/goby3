include(../../middleware/middleware_interprocess_forwarder/test.cmake)
create_middleware_interprocess_forwarder_test(udpm "")
# Alone: it shares the default multicast address and port with the other udpm tests, and
# multicast drops datagrams when the receiver is starved of CPU, while the test needs every one.
set_tests_properties(goby_test_middleware_interprocess_forwarder_udpm PROPERTIES RUN_SERIAL TRUE)
