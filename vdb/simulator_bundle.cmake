# The simulator is built and released separately. Its distribution manifest
# specifies the runtime modules; no checkout, state or build paths are installed.
if(NOT PDS_VDB_SIMULATOR_ROOT)
  message(FATAL_ERROR "Set PDS_VDB_SIMULATOR_ROOT to the standalone simulator to bundle its desktop runtime")
endif()
get_filename_component(_sim_root "${PDS_VDB_SIMULATOR_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
set(_manifest "${_sim_root}/desktop-runtime.json")
if(NOT EXISTS "${_manifest}")
  message(FATAL_ERROR "The selected simulator lacks desktop-runtime.json; use the desktop runtime from v1.2.1 or newer")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_manifest}")
file(READ "${_manifest}" _manifest_json)
string(JSON _format GET "${_manifest_json}" formatVersion)
if(NOT _format STREQUAL "1")
  message(FATAL_ERROR "Unsupported simulator desktop manifest format: ${_format}")
endif()
string(JSON _count LENGTH "${_manifest_json}" files)
if(_count LESS 1)
  message(FATAL_ERROR "Empty simulator runtime manifest")
endif()
math(EXPR _last "${_count}-1")
set(_runtime_files "${_manifest}")
foreach(_i RANGE 0 ${_last})
  string(JSON _file GET "${_manifest_json}" files ${_i})
  if(NOT (_file MATCHES "^[A-Za-z0-9_-]+\\.(py|json)$" OR _file MATCHES "^admin\\.(html|css|js)$")
     OR NOT EXISTS "${_sim_root}/${_file}")
    message(FATAL_ERROR "Unusable simulator runtime file in desktop-runtime.json: ${_file}")
  endif()
  list(APPEND _runtime_files "${_sim_root}/${_file}")
endforeach()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(_models "${CMAKE_CURRENT_BINARY_DIR}/generated-vdb-simulator/workstation-models.json")
add_custom_command(OUTPUT "${_models}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated-vdb-simulator"
  COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/export_simulator_models.py" "${_sim_root}" "${_models}"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/export_simulator_models.py" ${_runtime_files}
  VERBATIM)
# The multi-configuration generator places the executables under <config>/.
set(_runtime_dir "$<TARGET_FILE_DIR:paleo_vdb_local_agent>/vdb-simulator")
add_custom_target(paleo_vdb_simulator_runtime ALL
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${_runtime_dir}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_runtime_files} "${_models}" "${_runtime_dir}"
  DEPENDS "${_models}" VERBATIM)
if(TARGET paleo_data_demo)
  add_dependencies(paleo_data_demo paleo_vdb_simulator_runtime paleo_vdb_local_agent)
endif()
if(PDS_INSTALL)
  install(TARGETS paleo_vdb_local_agent RUNTIME DESTINATION bin COMPONENT VdbSimulator)
  install(FILES ${_runtime_files} "${_models}" DESTINATION bin/vdb-simulator COMPONENT VdbSimulator)
  if(TARGET paleo_data_demo)
    install(TARGETS paleo_data_demo RUNTIME DESTINATION bin)
  endif()
endif()
