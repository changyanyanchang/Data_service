# VDB exchange engine, extracted unchanged from feature/vdb-data-exchange: the V2.7 protocol
# transport, the offline field catalogue (A01/A02) and the JSON/LAS/SEG-Y codec. Object stores,
# job stores, the workstation agent and its debug window stay on that branch.
paleo_find_base_qt(Network)

add_library(vdb_exchange STATIC
  transport.cpp exchange.cpp files.cpp peer_trust.cpp)
add_library(Paleo::vdb_exchange ALIAS vdb_exchange)
set_target_properties(vdb_exchange PROPERTIES AUTOMOC OFF)
target_compile_features(vdb_exchange PUBLIC cxx_std_20)
target_include_directories(vdb_exchange PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>" "$<INSTALL_INTERFACE:include>"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(vdb_exchange PUBLIC paleo_data_service PRIVATE Qt6::Core Qt6::Network Qt6::Sql)
if(WIN32)
  target_link_libraries(vdb_exchange PRIVATE crypt32 advapi32)
endif()
if(MSVC)
  target_compile_options(vdb_exchange PRIVATE /W4)
endif()

if(PDS_BUILD_TESTS)
  # Engine-only contract tests. The fixture drives a scripted loopback helper and platform, so
  # no simulator, agent or object store is involved.
  function(paleo_add_vdb_test_binary target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE vdb_exchange Qt6::Core Qt6::Network Qt6::Sql)
    set_target_properties(${target} PROPERTIES AUTOMOC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  endfunction()

  paleo_add_vdb_test_binary(vdb_transport_tests transport_tests.cpp)
  add_test(NAME vdb_transport_contract COMMAND vdb_transport_tests)

  paleo_add_vdb_test_binary(vdb_tls_tests tls_tests.cpp)
  find_program(PDS_VDB_TEST_OPENSSL openssl)
  if(PDS_VDB_TEST_OPENSSL)
    add_test(NAME vdb_tls_contract COMMAND vdb_tls_tests "${PDS_VDB_TEST_OPENSSL}")
  else()
    add_test(NAME vdb_tls_contract COMMAND vdb_tls_tests)
  endif()
  set_tests_properties(vdb_tls_contract PROPERTIES SKIP_RETURN_CODE 77)
endif()

if(PDS_INSTALL)
  install(TARGETS vdb_exchange EXPORT PaleoDataServiceVdbTargets ARCHIVE DESTINATION lib)
  install(EXPORT PaleoDataServiceVdbTargets NAMESPACE Paleo:: DESTINATION lib/cmake/PaleoDataService)
endif()
