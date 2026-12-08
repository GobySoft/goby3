## set up function for external libraries errors
macro(goby_find_required_package package_name)
  find_package(${package_name} ${ARGN})
  string(TOUPPER ${package_name} package_name_upper)
  if(NOT ${package_name_upper}_FOUND AND NOT ${package_name}_FOUND)
    message(FATAL_ERROR "missing required external library: ${package_name}. Please run/read the goby/DEPENDENCIES script to resolve.")
  endif()
endmacro()

## find external packages, libraries, and headers for the entire goby project
#mandatory
goby_find_required_package(ProtobufGoby)
include_directories(${Protobuf_INCLUDE_DIRS})

string(STRIP ${protobuf_VERSION} PROTOC_VERSION_CLEAN)
message(STATUS "Using Protocol Buffers ${protobuf_VERSION}: ${Protobuf_INCLUDE_DIRS}")

#dccl
goby_find_required_package(DCCL)
message(STATUS "Using DCCL in ${DCCL_DIR}")

if(NOT DEFINED DCCL_INCLUDE_DIR)
  #for DCCL 3.0.3 and newer
  get_target_property(DCCL_INCLUDE_DIR dccl INTERFACE_INCLUDE_DIRECTORIES)
endif()

if(DCCL_INCLUDE_DIR)
  message(STATUS "\tIncluding DCCL protobuf dir: ${DCCL_INCLUDE_DIR}")
  include_directories("${DCCL_INCLUDE_DIR}")
  protobuf_include_dirs("${DCCL_INCLUDE_DIR}")
endif()

# Goby's messages declare their units with (dccl.field).udunits, and its code expects a field in
# degrees to keep degrees as its Boost Units type
set(DCCL_UDUNITS_CHECK_DIR "${CMAKE_BINARY_DIR}/CMakeFiles/dccl_udunits_check")
file(WRITE "${DCCL_UDUNITS_CHECK_DIR}/udunits_check.proto"
  "syntax = \"proto2\";\nimport \"dccl/option_extensions.proto\";\nmessage GobyDCCLUdunitsCheck { optional double x = 1 [(dccl.field).udunits = \"degree\"]; }\n")
execute_process(
  COMMAND ${PROTOBUF_PROTOC_EXECUTABLE} --cpp_out ${DCCL_UDUNITS_CHECK_DIR} --dccl_out ${DCCL_UDUNITS_CHECK_DIR}
          -I${DCCL_UDUNITS_CHECK_DIR} -I${DCCL_INCLUDE_DIR} -I${PROTOBUF_INCLUDE_DIR}
          ${DCCL_UDUNITS_CHECK_DIR}/udunits_check.proto
  RESULT_VARIABLE DCCL_UDUNITS_CHECK_RESULT OUTPUT_QUIET ERROR_VARIABLE DCCL_UDUNITS_CHECK_ERROR)
set(DCCL_UDUNITS_CHECK_ACCESSORS "")
if(DCCL_UDUNITS_CHECK_RESULT EQUAL 0)
  file(STRINGS "${DCCL_UDUNITS_CHECK_DIR}/udunits_check.pb.h" DCCL_UDUNITS_CHECK_ACCESSORS REGEX "degree::system> x_unit;")
endif()
if(NOT DCCL_UDUNITS_CHECK_ACCESSORS)
  message(FATAL_ERROR "Goby requires DCCL 5.2 or newer, with its protoc-gen-dccl built with both UDUNITS-2 (libudunits2-dev) and Boost Units (libboost-dev): the DCCL found in ${DCCL_DIR} did not generate Boost Units accessors in degrees for a field with (dccl.field).udunits = \"degree\". ${DCCL_UDUNITS_CHECK_ERROR}")
endif()

#proj
goby_find_required_package(Proj)

#shared library suffix
add_definitions(-DSHARED_LIBRARY_SUFFIX="${CMAKE_SHARED_LIBRARY_SUFFIX}")

#optional
## ncurses
set(CURSES_USE_NCURSES TRUE)
set(CURSES_NEED_NCURSES TRUE)
find_package(Curses QUIET)
set(CURSES_DOC_STRING "Enable NCurses GUI components (requires libncurses-dev)")
if(CURSES_FOUND)
  option(enable_ncurses ${CURSES_DOC_STRING} ON)
else()
  option(enable_ncurses ${CURSES_DOC_STRING} OFF)
  message(">> setting enable_ncurses to OFF ... if you need this functionality: 1) install libncurses-dev; 2) run cmake -Denable_ncurses=ON")
endif()

option(enable_janus_acomms "Enable Janus Acomms Driver" OFF)

if(enable_ncurses)
  goby_find_required_package(Curses)  
  add_definitions(-DHAS_NCURSES)
  include_directories(${CURSES_INCLUDE_DIR})
endif()
mark_as_advanced(CURSES_CURSES_H_PATH CURSES_FORM_LIBRARY CURSES_HAVE_CURSES_H)


#GMP
find_package(GMP QUIET)
set(GMP_DOC_STRING "Use GMP instead of boost::multiprecision::cpp_int (faster, but requires libgmp-dev)")
if(GMP_FOUND)
  option(enable_gmp ${GMP_DOC_STRING} ON)
else()
  option(enable_gmp ${GMP_DOC_STRING} OFF)
  message(">> setting enable_gmp to OFF ... if you need this functionality: 1) install libgmp-dev; 2) run cmake -Denable_gmp=ON")
endif()

if(enable_gmp)
  goby_find_required_package(GMP)  
  add_definitions(-DHAS_GMP)
endif()

## Sqlite3
find_package(Sqlite3 QUIET)
set(SQLITE_DOC_STRING "Enable SQLite3 database components (requires libsqlite3-dev: http://www.sqlite.org)")
if(SQLITE3_FOUND)
  option(enable_sqlite ${SQLITE_DOC_STRING} ON)
else()
  option(enable_sqlite ${SQLITE_DOC_STRING} OFF)
  message(">> setting enable_sqlite to OFF ... if you need this functionality: 1) install libsqlite3-dev; 2) run cmake -Denable_sqlite=ON")
endif()

## HDF5
find_package(HDF5 QUIET COMPONENTS C CXX)
set(HDF5_DOC_STRING "Enable HDF5 file format tools (requires libhdf5-dev: https://www.hdfgroup.org/HDF5)")
if(HDF5_FOUND)
  option(enable_hdf5 ${HDF5_DOC_STRING} ON)
  include_directories(SYSTEM ${HDF5_INCLUDE_DIRS})
  add_definitions(${HDF5_DEFINITIONS})
else()
  option(enable_hdf5 ${HDF5_DOC_STRING} OFF)
  message(">> setting enable_hdf5 to OFF ... if you need this functionality: 1) install libhdf5-dev; 2) run cmake -Denable_hdf5=ON")
endif()

if(enable_hdf5)
  goby_find_required_package(HDF5)  
  add_definitions(-DHAS_HDF5)
endif()

## NetCDF
# by path rather than netCDF's imported target, which libgoby's exported link interface would then
# name, failing find_package(goby) in projects that have not found netCDF themselves
find_path(NETCDF_INCLUDE_DIR netcdf.h)
find_library(NETCDF_LIBRARY netcdf)
if(NETCDF_INCLUDE_DIR AND NETCDF_LIBRARY)
  set(netCDF_FOUND TRUE)
  set(NETCDF_LIBRARIES ${NETCDF_LIBRARY})
  include_directories(SYSTEM ${NETCDF_INCLUDE_DIR})
endif()
set(NETCDF_DOC_STRING "Enable NetCDF (CF conventions) output for 'goby log convert' (requires libnetcdf-dev: https://www.unidata.ucar.edu/software/netcdf)")
if(netCDF_FOUND)
  option(enable_netcdf ${NETCDF_DOC_STRING} ON)
else()
  option(enable_netcdf ${NETCDF_DOC_STRING} OFF)
  message(">> setting enable_netcdf to OFF ... if you need this functionality: 1) install libnetcdf-dev; 2) run cmake -Denable_netcdf=ON")
endif()

if(enable_netcdf)
  if(NOT netCDF_FOUND)
    message(FATAL_ERROR "enable_netcdf is ON but the NetCDF C library was not found")
  endif()
  add_definitions(-DHAS_NETCDF)
endif()

## yaml-cpp
find_package(yaml-cpp QUIET)
set(YAML_DOC_STRING "Enable YAML test files for 'goby zeromq test' and 'goby udpm test' (requires libyaml-cpp-dev)")
if(yaml-cpp_FOUND)
  option(enable_yaml ${YAML_DOC_STRING} ON)
else()
  option(enable_yaml ${YAML_DOC_STRING} OFF)
  message(">> setting enable_yaml to OFF ... if you need this functionality: 1) install libyaml-cpp-dev; 2) run cmake -Denable_yaml=ON")
endif()

if(enable_yaml)
  goby_find_required_package(yaml-cpp)
  add_definitions(-DHAS_YAML_CPP)
endif()

# OpenSSL
find_package(OpenSSL QUIET)
set(OPENSSL_DOC_STRING "Enable OpenSSL components")
if(OPENSSL_FOUND)
  option(enable_openssl ${OPENSSL_DOC_STRING} ON)
else()
  option(enable_openssl ${OPENSSL_DOC_STRING} OFF)
  message(">> setting enable_openssl to OFF ... if you need this functionality: 1) install libopenssl-dev; 2) run cmake -Denable_openssl=ON")
endif()

if(enable_openssl)
  goby_find_required_package(OpenSSL)
  add_definitions(-DHAS_OPENSSL)
endif()

## Wt
find_package(Wt QUIET)
set(WT_DOC_STRING "Enable Wt web browser GUI components (requires libwt-dev, libwtdbo-dev, libwtdbosqlite-dev, and libwthttp-dev: http://www.webtoolkit.eu/wt)")
#find resources directory
find_path(Wt_RESOURCES_DIR_BASE share/Wt/resources/plus.gif /usr /usr/local)
if(Wt_FOUND AND Wt_RESOURCES_DIR_BASE)
  option(enable_wt ${WT_DOC_STRING} ON)
else()
  option(enable_wt ${WT_DOC_STRING} OFF)
  message(">> setting enable_wt to OFF ... if you need this functionality: 1) install libwt-dev, libwtdbo-dev, libwtdbosqlite-dev, and libwthttp-dev; 2) run cmake -Denable_wt=ON")
endif()

if(enable_wt)
  goby_find_required_package(Wt)
  get_target_property(Wt_INCLUDE_DIR Wt::Wt INTERFACE_INCLUDE_DIRECTORIES)
  include_directories(SYSTEM ${Wt_INCLUDE_DIR})
  set(Wt_RESOURCES_DIR "${Wt_RESOURCES_DIR_BASE}/share/Wt/resources")
  add_custom_command(OUTPUT WtResourcesLink COMMAND ${CMAKE_COMMAND} -E create_symlink ${Wt_RESOURCES_DIR} ${goby_SHARE_DIR}/goby/liaison/resources)
  add_custom_target(wt_link ALL DEPENDS WtResourcesLink)
endif()  

## Mavlink
set(MAVLINK_DOC_STRING "Build the MAVLink marshalling language support library (requires MavLink C++11 v2.0 headers, libmavlink-dev)")
find_package(MAVLINK QUIET)
if(MAVLINK_FOUND)
  include_directories(SYSTEM ${MAVLINK_INCLUDE_DIR})
  message(STATUS "Using MAVLink in ${MAVLINK_INCLUDE_DIR}")
  option(enable_mavlink ${MAVLINK_DOC_STRING} ON)
else()
  option(enable_mavlink ${MAVLINK_DOC_STRING} OFF)
  message(">> setting enable_mavlink to OFF ... if you need this functionality: 1) install MAVLink v2.0 C++11 headers (\"apt install libmavlink-dev\" from packages.gobysoft.org); 2) run cmake -Denable_mavlink=ON")
endif()

## AIS library
set(AIS_DOC_STRING "Build the Automatic Identification System (AIS) parsing components (requires libais-dev)")
find_package(AIS QUIET)
if(AIS_FOUND)
  include_directories(SYSTEM ${AIS_INCLUDE_DIR})
  message(STATUS "Using libais in ${AIS_INCLUDE_DIR}")
  option(enable_ais ${AIS_DOC_STRING} ON)
else()
  option(enable_ais ${AIS_DOC_STRING} OFF)
  message(">> setting enable_ais to OFF ... if you need this functionality: 1) install libais (\"apt install libais-dev\" from packages.gobysoft.org or from source at https://github.com/GobySoft/libais); 2) run cmake -Denable_ais=ON")
endif()

## LLVM (for goby_clang_tool)
include(FindLLVMForGoby)

#latex, for documentation
find_package(LATEX QUIET)
set(LATEX_DOC_STRING "Build documentation (requires Doxygen, LaTeX, XeLaTeX, and certain fonts)")
option(build_doc ${LATEX_DOC_STRING} OFF)

# the *_stub_interface_viz targets require graphviz's 'dot' to render the interface
# diagrams into images, so only build them (and thus require graphviz) as part of the
# documentation build, not the default build
macro(generate_middleware_interfaces target)
  if(enable_llvm)
    if(build_doc)
      goby_export_interface(${target} ${goby_INTERFACES_DIR} "${CMAKE_BINARY_DIR}/share/goby/doc/html/images" ${target}_YML_OUT)
    else()
      goby_export_interface(${target} ${goby_INTERFACES_DIR} "" ${target}_YML_OUT)
    endif()
  endif()
endmacro()

## Mysql (for GEOV)
set(MYSQL_DOC_STRING "Build the MySQL components (requires libmysqlclient-dev)")
find_package(MYSQL QUIET)
if(MYSQL_FOUND)
  include_directories(SYSTEM ${MYSQL_INCLUDE_DIR})
  message(STATUS "Using libmysqlclient in ${MYSQL_INCLUDE_DIR}")
  option(enable_mysql ${MYSQL_DOC_STRING} ON)
else()
  message(">> setting enable_mysql to OFF ... if you need this functionality: 1) install libmysqlclient-dev (\"apt install libmysqlclient-dev\"; 2) run cmake -Denable_mysql=ON")
  option(enable_mysql ${MYSQL_DOC_STRING} OFF)
endif()

## set flags
macro(goby_install_lib target_lib component)
  set_property(TARGET ${target_lib} APPEND PROPERTY INTERFACE_INCLUDE_DIRECTORIES
    $<BUILD_INTERFACE:${goby_INC_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>  # <prefix>/include
    )

  set(config_target "goby_${component}-config")
  string(TOUPPER ${component} component_upper)
  set(library_list "GOBY_${component_upper}_LIBRARY_LIST")
  
  install(TARGETS ${target_lib} EXPORT ${config_target}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
  list(APPEND ${library_list} ${target_lib})
  set(${library_list} ${${library_list}} CACHE INTERNAL "${library_list}")
endmacro()

## boost
set(BOOST_COMPONENTS date_time program_options)
find_package(Boost 1.58.0 REQUIRED)
if(Boost_VERSION VERSION_GREATER_EQUAL 1.86.0)
  # boost process is no longer header only in 1.86+
  list(APPEND BOOST_COMPONENTS process)
endif()
goby_find_required_package(Boost 1.58.0 REQUIRED COMPONENTS ${BOOST_COMPONENTS})

# Used by goby-config.cmake.in
set(Boost_VERSION "${Boost_VERSION}" PARENT_SCOPE)
set(BOOST_COMPONENTS "${BOOST_COMPONENTS}" PARENT_SCOPE)

include_directories(SYSTEM ${Boost_INCLUDE_DIRS})

protobuf_generate_cpp_dccl(BASE_PROTO_SRCS BASE_PROTO_HDRS 
  protobuf/option_extensions.proto
  )


include(acomms/src.cmake)
include(util/src.cmake)
include(time/src.cmake)
include(middleware/src.cmake)
include(udpm/src.cmake)

# transport-neutral tools (goby test) describe zeromq endpoints without linking goby_zeromq
protobuf_generate_cpp_dccl(ZEROMQ_CONFIG_PROTO_SRCS ZEROMQ_CONFIG_PROTO_HDRS
  zeromq/protobuf/interprocess_config.proto
  )

if(NOT enable_janus_acomms)
  list(FILTER ACOMMS_SRC EXCLUDE REGEX ".*janus_driver.cpp")
endif()

add_library(goby
  ${BASE_PROTO_SRCS} ${BASE_PROTO_HDRS}
  ${ACOMMS_SRC}
  ${UTIL_SRC}
  ${TIME_SRC}
  ${MIDDLEWARE_SRC}
  ${UDPM_SRC}
  ${ZEROMQ_CONFIG_PROTO_SRCS} ${ZEROMQ_CONFIG_PROTO_HDRS}
  )


target_link_libraries(goby
  dccl
  dccl_arithmetic
  ${Boost_LIBRARIES}
  protobuf::libprotobuf
  ${PROJ_LIBRARY}
  )


if(enable_janus_acomms)
  if(NOT JANUS_ROOT_DIR)
    message(FATAL_ERROR "You must set JANUS_ROOT_DIR to the Top level directory for JANUS library (cmake -DJANUS_ROOT_DIR=/path/to/janus-c)")
  endif()

  target_include_directories(goby SYSTEM PUBLIC ${JANUS_ROOT_DIR}/src/c ${JANUS_ROOT_DIR}/build/cmake_generated)
  add_definitions(-DENABLE_JANUS_ACOMMS)
  target_link_libraries(goby
    janus 
    fftw3
    asound
    pulse-simple
    pulse
    ${JANUS_ROOT_DIR}/build/libplugin_016_00.so
    ${JANUS_ROOT_DIR}/build/libplugin_016_01.so
  )
endif()

if(enable_gmp)
  target_link_libraries(goby ${GMP_LIBRARIES})
endif()

if(enable_openssl)
  target_link_libraries(goby ${OPENSSL_LIBRARIES})
endif()

if(enable_ncurses)
  target_link_libraries(goby ${CURSES_LIBRARIES})
endif()

if(enable_ais)
  target_link_libraries(goby ${AIS_LIBRARIES})
endif()


if(enable_hdf5)
  target_link_libraries(goby ${HDF5_CXX_LIBRARIES})
endif()

if(enable_netcdf)
  target_link_libraries(goby ${NETCDF_LIBRARIES})
endif()

set_target_properties(goby PROPERTIES VERSION "${GOBY_VERSION}" SOVERSION "${GOBY_SOVERSION}")

goby_install_lib(goby core)

## zeromq
find_package(ZeroMQ QUIET)
set(ZEROMQ_DOC_STRING "Enable ZeroMQ Transport Layer components (requires libzmq3-dev: http://www.zeromq.org/)")
if(ZEROMQ_FOUND)
  option(build_zeromq ${ZEROMQ_DOC_STRING} ON)
else()
  option(build_zeromq ${ZEROMQ_DOC_STRING} OFF)
  message(">> setting build_zeromq to OFF ... if you need this functionality: 1) install libzmq-dev; 2) run cmake -Dbuild_zeromq=ON")
endif()

if(build_zeromq)
  goby_find_required_package(ZeroMQ)
  include_directories(${ZeroMQ_INCLUDE_DIRS})

  add_subdirectory(zeromq)
  
  #export config for goby_zeromq libraries
  install(EXPORT goby_zeromq-config DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/goby)
  #configuration export - local build version
  export(TARGETS ${GOBY_ZEROMQ_LIBRARY_LIST} FILE ${CMAKE_BINARY_DIR}/goby_zeromq-config.cmake)
endif()

## zenoh
find_package(zenohc QUIET CONFIG)
find_package(zenohcxx QUIET CONFIG)
set(ZENOH_DOC_STRING "Enable Zenoh Transport Layer components (requires libzenohc-dev and libzenohcpp-dev: https://zenoh.io/)")
if(zenohc_FOUND AND zenohcxx_FOUND)
  option(build_zenoh ${ZENOH_DOC_STRING} ON)
else()
  option(build_zenoh ${ZENOH_DOC_STRING} OFF)
  message(">> setting build_zenoh to OFF ... if you need this functionality: 1) install libzenohc-dev and libzenohcpp-dev from https://download.eclipse.org/zenoh/debian-repo/ (or run './DEPENDENCIES -z'); 2) run cmake -Dbuild_zenoh=ON")
endif()

if(build_zenoh)
  # zenohcxx is header only and packaged Architecture: all, but its CMake configuration declares
  # the pointer size of the machine it was built on, so CMake rejects it on a 32-bit build
  if(NOT zenohcxx_FOUND AND CMAKE_SIZEOF_VOID_P AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "build_zenoh requires a 64-bit target: the packaged zenohcxx CMake configuration is marked 64-bit only, so it cannot be used for this ${CMAKE_SIZEOF_VOID_P}-byte-pointer build")
  endif()

  goby_find_required_package(zenohc CONFIG)
  goby_find_required_package(zenohcxx CONFIG)

  add_subdirectory(zenoh)

  #export config for goby_zenoh libraries
  install(EXPORT goby_zenoh-config DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/goby)
  #configuration export - local build version
  export(TARGETS ${GOBY_ZENOH_LIBRARY_LIST} FILE ${CMAKE_BINARY_DIR}/goby_zenoh-config.cmake)
endif()

## MOOS 
#first try to find v10 MOOS
find_package(MOOS 10 QUIET NO_MODULE)
set(MOOS_DOC_STRING "Build the Acoustic Communications MOOS apps (pAcommsHandler, etc.)")
if(MOOS_FOUND)
  #new MOOS 10
  set(MOOS_LIBRARIES MOOS)
  set(MOOS_LIBRARY_HEADER "MOOS/libMOOS/MOOSLib.h" PARENT_SCOPE)
  include_directories(${MOOS_INCLUDE_DIRS})
  option(build_moos ${MOOS_DOC_STRING} ON)

else()
  option(build_moos ${MOOS_DOC_STRING} OFF)
  message(">> setting build_moos to OFF ... if you need this functionality: 1) install MOOS and libproj-dev; 2) run cmake -Dbuild_moos=ON")
endif()


if(build_moos)
  goby_find_required_package(MOOS 10 NO_MODULE)

  add_subdirectory(moos)

  #export config for goby_moos libraries
  install(EXPORT goby_moos-config DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/goby)
  #configuration export - local build version
  export(TARGETS ${GOBY_MOOS_LIBRARY_LIST} FILE ${CMAKE_BINARY_DIR}/goby_moos-config.cmake)
endif(build_moos)

if(build_doc)
  add_subdirectory(doc)
endif()

if(enable_testing)
  add_subdirectory(test)
endif()

option(build_apps "Build applications (as well as libraries)" ON)

if(build_apps)
  add_subdirectory(apps)
endif()
