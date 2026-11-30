paleo_find_base_qt(Network)

add_library(vdb_exchange STATIC
  transport.cpp exchange.cpp files.cpp peer_trust.cpp sync.cpp sync_send.cpp
  workstation/ipc.cpp workstation/client.cpp workstation/catalog.cpp
  workstation/project_client.cpp workstation/project_codec.cpp)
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

function(paleo_add_vdb_agent target)
  add_executable(${target} workstation/agent.cpp workstation/probe.cpp
    workstation/project_commands.cpp workstation/subscriptions.cpp)
  target_link_libraries(${target} PRIVATE vdb_exchange paleo_data_service Qt6::Core Qt6::Network)
  set_target_properties(${target} PROPERTIES AUTOMOC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endfunction()

paleo_add_vdb_agent(paleo_vdb_agent)
set(PDS_VDB_SIMULATOR_ROOT "" CACHE PATH "Standalone VDB simulator source used for contract tests or a desktop bundle")
option(PDS_INSTALL_VDB_SIMULATOR "Bundle the standalone loopback VDB platform with the data-service workstation" OFF)
if(PDS_BUILD_TESTS OR PDS_INSTALL_VDB_SIMULATOR)
  paleo_add_vdb_agent(paleo_vdb_local_agent)
  target_compile_definitions(paleo_vdb_local_agent PRIVATE PDS_LOCAL_VDB_SIMULATOR)
endif()
if(PDS_INSTALL_VDB_SIMULATOR)
  include(${CMAKE_CURRENT_SOURCE_DIR}/simulator_bundle.cmake)
endif()
set(_vdb_window_sources ../demo/vdb/window.cpp ../demo/vdb/project_panel.cpp ../demo/vdb/dataset_picker.cpp ../demo/vdb/local_model_catalog.cpp)
if(TARGET paleo_data_demo)
  target_sources(paleo_data_demo PRIVATE ${_vdb_window_sources})
  target_link_libraries(paleo_data_demo PRIVATE vdb_exchange)
  target_compile_definitions(paleo_data_demo PRIVATE PDS_ENABLE_VDB_WINDOW)
  add_dependencies(paleo_data_demo paleo_vdb_agent)
  if(PDS_INSTALL_VDB_SIMULATOR)
    target_sources(paleo_data_demo PRIVATE ../demo/vdb/local_session.cpp)
    target_compile_definitions(paleo_data_demo PRIVATE PDS_ENABLE_LOCAL_VDB_WINDOW)
  endif()
endif()

if(PDS_BUILD_TESTS)
  function(paleo_add_vdb_test_binary target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE vdb_exchange paleo_data_service Qt6::Core Qt6::Network Qt6::Sql)
    set_target_properties(${target} PROPERTIES AUTOMOC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  endfunction()

  paleo_add_vdb_test_binary(vdb_send_tests send_tests.cpp)
  add_test(NAME vdb_send_contract COMMAND vdb_send_tests)
  paleo_add_vdb_test_binary(vdb_receive_tests sync_receive_tests.cpp)
  add_test(NAME vdb_receive_contract COMMAND vdb_receive_tests)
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

  paleo_add_vdb_test_binary(vdb_workstation_tests workstation/ipc_tests.cpp)
  add_dependencies(vdb_workstation_tests paleo_vdb_agent)
  add_test(NAME vdb_workstation_contract COMMAND vdb_workstation_tests)
  paleo_add_vdb_test_binary(vdb_large_file_tests large_file_tests.cpp)
  option(PDS_VDB_ENABLE_SCALE_TESTS "Run the full 4 GiB VDB transfer" OFF)
  if(PDS_VDB_ENABLE_SCALE_TESTS)
    add_test(NAME vdb_large_file_contract COMMAND vdb_large_file_tests)
    set_tests_properties(vdb_large_file_contract PROPERTIES LABELS "large" TIMEOUT 900 SKIP_RETURN_CODE 77)
  endif()

  add_library(vdb_local_host_ui STATIC ../demo/vdb/local_host.cpp ${_vdb_window_sources})
  target_link_libraries(vdb_local_host_ui PUBLIC paleo_demo_ui vdb_exchange)
  target_include_directories(vdb_local_host_ui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(paleo_vdb_local_window WIN32 ../demo/vdb/local_main.cpp)
  target_link_libraries(paleo_vdb_local_window PRIVATE vdb_local_host_ui)
  set_target_properties(paleo_vdb_local_window PROPERTIES AUTOMOC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  add_dependencies(paleo_vdb_local_window paleo_vdb_local_agent)

  paleo_add_vdb_test_binary(vdb_simulator_e2e simulator_e2e.cpp)
  add_dependencies(vdb_simulator_e2e paleo_vdb_local_agent)
  find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
  if(PDS_VDB_SIMULATOR_ROOT)
    get_filename_component(_vdb_simulator_tests "${PDS_VDB_SIMULATOR_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
    foreach(script IN ITEMS server.py acceptance.py all_groups.py group_expectations.py test_protocol.py check_fixtures.py)
      if(NOT EXISTS "${_vdb_simulator_tests}/${script}")
        message(FATAL_ERROR "PDS_VDB_SIMULATOR_ROOT has no ${script}: ${_vdb_simulator_tests}")
      endif()
    endforeach()
  else()
    set(_vdb_simulator_tests "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_simulator")
  endif()
  add_executable(vdb_host_window_tests ../tests/vdb_host_window_tests.cpp)
  target_link_libraries(vdb_host_window_tests PRIVATE vdb_local_host_ui)
  set_target_properties(vdb_host_window_tests PROPERTIES AUTOMOC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  add_dependencies(vdb_host_window_tests paleo_vdb_local_agent vdb_simulator_e2e)
  if(PDS_INSTALL_VDB_SIMULATOR)
    add_executable(vdb_integrated_window_tests ../tests/vdb_integrated_window.cpp ../demo/vdb/local_session.cpp)
    target_link_libraries(vdb_integrated_window_tests PRIVATE vdb_local_host_ui)
    set_target_properties(vdb_integrated_window_tests PROPERTIES AUTOMOC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    add_dependencies(vdb_integrated_window_tests paleo_vdb_simulator_runtime paleo_vdb_local_agent)
    add_test(NAME vdb_integrated_host_toolbar COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_integrated_window.py" --driver "$<TARGET_FILE:vdb_integrated_window_tests>"
      --simulator "$<TARGET_FILE_DIR:paleo_vdb_local_agent>/vdb-simulator")
    set_tests_properties(vdb_integrated_host_toolbar PROPERTIES TIMEOUT 200)
  endif()
  add_test(NAME vdb_host_window_contract COMMAND "${Python3_EXECUTABLE}" -B
    "${_vdb_simulator_tests}/acceptance.py" --driver "$<TARGET_FILE:vdb_simulator_e2e>"
    --agent "$<TARGET_FILE:paleo_vdb_local_agent>" --helper-port 0 --port 0
    --host-ui-verifier "$<TARGET_FILE:vdb_host_window_tests>")
  set_tests_properties(vdb_host_window_contract PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 240)
  if(PDS_VDB_SIMULATOR_ROOT)
    set_property(TEST vdb_host_window_contract APPEND PROPERTY ENVIRONMENT "PDS_VDB_VERIFY_REFERENCE_UI=1")
  endif()
  paleo_add_vdb_test_binary(vdb_test_field_matrix ../examples/vdb_workstation/field_catalog.cpp)
  add_test(NAME vdb_attachment_field_matrix COMMAND "${Python3_EXECUTABLE}" -B
    "${_vdb_simulator_tests}/group_expectations.py" --exporter "$<TARGET_FILE:vdb_test_field_matrix>")
  if(EXISTS "${_vdb_simulator_tests}/field_rule_matrix.py")
    add_test(NAME vdb_field_rule_matrix COMMAND "${Python3_EXECUTABLE}" -B
      "${_vdb_simulator_tests}/field_rule_matrix.py" --native-batch "$<TARGET_FILE:vdb_codec_tests>")
    set_tests_properties(vdb_field_rule_matrix PROPERTIES TIMEOUT 240)
  endif()
  add_test(NAME vdb_simulator_e2e_contract COMMAND "${Python3_EXECUTABLE}" -B
    "${_vdb_simulator_tests}/acceptance.py" --driver "$<TARGET_FILE:vdb_simulator_e2e>"
    --agent "$<TARGET_FILE:paleo_vdb_local_agent>" --helper-port 0 --port 0)
  set_tests_properties(vdb_simulator_e2e_contract PROPERTIES TIMEOUT 420)
  paleo_add_vdb_test_binary(vdb_group_acceptance group_acceptance.cpp)
  add_dependencies(vdb_group_acceptance paleo_vdb_local_agent)
  add_test(NAME vdb_all_groups_contract COMMAND "${Python3_EXECUTABLE}" -B
    "${_vdb_simulator_tests}/all_groups.py" --driver "$<TARGET_FILE:vdb_group_acceptance>"
    --agent "$<TARGET_FILE:paleo_vdb_local_agent>")
  set_tests_properties(vdb_all_groups_contract PROPERTIES TIMEOUT 900)
  if(PDS_VDB_SIMULATOR_ROOT)
    paleo_add_vdb_test_binary(vdb_site_sample_tests site_sample_tests.cpp)
    target_sources(vdb_site_sample_tests PRIVATE projection_acceptance.cpp ../demo/vdb/local_model_catalog.cpp)
    add_dependencies(vdb_site_sample_tests paleo_vdb_local_agent)
    add_test(NAME vdb_site_sample_contract COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_site_sample.py" --simulator "${_vdb_simulator_tests}"
      --driver "$<TARGET_FILE:vdb_site_sample_tests>" --agent "$<TARGET_FILE:paleo_vdb_local_agent>")
    set_tests_properties(vdb_site_sample_contract PROPERTIES TIMEOUT 180)
    add_test(NAME vdb_target_crs_contract COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_target_crs.py" --simulator "${_vdb_simulator_tests}"
      --driver "$<TARGET_FILE:vdb_site_sample_tests>" --agent "$<TARGET_FILE:paleo_vdb_local_agent>")
    set_tests_properties(vdb_target_crs_contract PROPERTIES TIMEOUT 180)
    if(EXISTS "${_vdb_simulator_tests}/field_rule_matrix.py")
      foreach(nameCase IN ITEMS well-only bore-only)
        add_test(NAME vdb_head_name_${nameCase} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_target_crs.py" --simulator "${_vdb_simulator_tests}"
          --driver "$<TARGET_FILE:vdb_site_sample_tests>" --agent "$<TARGET_FILE:paleo_vdb_local_agent>"
          --name-input ${nameCase})
        set_tests_properties(vdb_head_name_${nameCase} PROPERTIES TIMEOUT 180)
      endforeach()
    endif()
    if(PDS_VDB_TEST_OPENSSL)
      if(EXISTS "${_vdb_simulator_tests}/web_roundtrip.py")
        add_test(NAME vdb_web_management_roundtrip COMMAND "${Python3_EXECUTABLE}" -B
          "${_vdb_simulator_tests}/web_roundtrip.py"
          --driver "$<TARGET_FILE:vdb_site_sample_tests>" --agent "$<TARGET_FILE:paleo_vdb_local_agent>")
        set_tests_properties(vdb_web_management_roundtrip PROPERTIES TIMEOUT 360
          ENVIRONMENT "PALEO_VDB_SIM_OPENSSL=${PDS_VDB_TEST_OPENSSL}")
      endif()
      if(PDS_INSTALL AND PDS_INSTALL_VDB_SIMULATOR AND TARGET paleo_data_demo)
        add_test(NAME vdb_installed_exchange_contract COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_installed_exchange.py" --cmake "${CMAKE_COMMAND}"
          --build "${CMAKE_BINARY_DIR}" --config "$<CONFIG>" --driver "$<TARGET_FILE:vdb_site_sample_tests>")
        set_tests_properties(vdb_installed_exchange_contract PROPERTIES TIMEOUT 360
          ENVIRONMENT "PALEO_VDB_SIM_OPENSSL=${PDS_VDB_TEST_OPENSSL}")
      endif()
      foreach(profile IN ITEMS self-signed chain)
        add_test(NAME vdb_site_sample_https_${profile} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_site_sample.py" --simulator "${_vdb_simulator_tests}"
          --driver "$<TARGET_FILE:vdb_site_sample_tests>" --agent "$<TARGET_FILE:paleo_vdb_local_agent>" --tls ${profile})
        set_tests_properties(vdb_site_sample_https_${profile} PROPERTIES TIMEOUT 180)
        if(EXISTS "${_vdb_simulator_tests}/handshake_flow.py")
          add_test(NAME vdb_cec_panel_${profile} COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/../tests/vdb_handshake_panel.py" --simulator "${_vdb_simulator_tests}"
            --panel "$<TARGET_FILE:vdb_host_window_tests>" --driver "$<TARGET_FILE:vdb_simulator_e2e>"
            --agent "$<TARGET_FILE:paleo_vdb_local_agent>" --tls ${profile})
          set_tests_properties(vdb_cec_panel_${profile} PROPERTIES TIMEOUT 240)
        endif()
      endforeach()
    endif()
  endif()
  add_test(NAME vdb_simulator_wire_contract COMMAND "${Python3_EXECUTABLE}" -B
    "${_vdb_simulator_tests}/test_protocol.py")
  add_test(NAME vdb_simulator_fixtures COMMAND "${Python3_EXECUTABLE}" -B
    "${_vdb_simulator_tests}/check_fixtures.py" "$<TARGET_FILE:vdb_codec_tests>")
  add_executable(vdb_dataset_picker_tests ../tests/vdb_dataset_picker_tests.cpp ../demo/vdb/dataset_picker.cpp)
  target_link_libraries(vdb_dataset_picker_tests PRIVATE vdb_exchange Qt6::Widgets)
  set_target_properties(vdb_dataset_picker_tests PROPERTIES AUTOMOC OFF)
  add_test(NAME vdb_dataset_picker_contract COMMAND vdb_dataset_picker_tests -platform offscreen)
endif()

if(PDS_INSTALL)
  install(TARGETS paleo_vdb_agent RUNTIME DESTINATION bin)
  install(TARGETS vdb_exchange EXPORT PaleoDataServiceVdbTargets ARCHIVE DESTINATION lib)
  install(EXPORT PaleoDataServiceVdbTargets NAMESPACE Paleo:: DESTINATION lib/cmake/PaleoDataService)
  install(DIRECTORY ../examples/vdb_workstation/ DESTINATION share/PaleoDataService/examples/vdb_workstation)
endif()
