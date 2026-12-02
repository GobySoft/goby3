include(../../middleware/multi_thread_app1/test.cmake)
create_multi_thread_app1_test(udpm "")
# on the default multicast address and port, so it hears the other udpm test that uses them
set_property(TEST goby_test_middleware_multi_thread_app1_udpm APPEND PROPERTY RESOURCE_LOCK udpm_default_port)
