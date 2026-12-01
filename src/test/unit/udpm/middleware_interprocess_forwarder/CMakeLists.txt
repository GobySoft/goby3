include(../../middleware/middleware_interprocess_forwarder/test.cmake)
create_middleware_interprocess_forwarder_test(udpm "")
# on the default multicast address and port, so it hears the other udpm tests that use them
set_property(TEST goby_test_middleware_interprocess_forwarder_udpm APPEND PROPERTY RESOURCE_LOCK udpm_default_port)
