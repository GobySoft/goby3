add_subdirectory(middleware_interthread)
add_subdirectory(middleware_intervehicle_metadata)
add_subdirectory(publisher_subscriber_options)

add_subdirectory(dccl_load_library)

add_subdirectory(log)
add_subdirectory(log_rules)
add_subdirectory(log_convert)
add_subdirectory(log_hierarchical)
add_subdirectory(log_cf_metadata)
add_subdirectory(log_time_shift)

if(enable_hdf5)
  add_subdirectory(hdf5)
endif()

if(enable_netcdf)
  add_subdirectory(netcdf)
endif()

if(enable_mavlink)
  add_subdirectory(mavlink)
endif()

add_subdirectory(json)
add_subdirectory(pubsub_test)

add_subdirectory(pubsub_test_tool)
add_subdirectory(interface_tool)
add_subdirectory(clang_tool_gen)
