# Core tests: vc_core only (no GUI, no audio devices). Runs on Linux and Windows.

add_executable(vc_tests
  TestMain.cpp
  AllocationGuard.cpp
  test_core.cpp
)
target_link_libraries(vc_tests PRIVATE VoiceChanger::vc_core)
target_include_directories(vc_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Register each test case separately with CTest. The list is kept here (rather
# than discovered at build time) so `ctest -N` works right after configure.
set(VC_TEST_CASES
  passthrough_is_bit_exact_with_zero_delay
  passthrough_channel_mapping
  passthrough_mute_ramps_without_clicks
  latency_breakdown_math
  level_meter_holds_peak_until_read
  settings_json_round_trip
  buffer_size_tuner_steps_up_on_xruns_then_settles
  device_mode_policy_prefers_lowest_latency
  offline_selftest_passes
  allocation_guard_detects_allocations
  realtime_path_does_not_allocate
)

foreach(test_case IN LISTS VC_TEST_CASES)
  add_test(NAME ${test_case} COMMAND vc_tests ${test_case})
endforeach()

# Guard against a test being added to the source but not to the list above.
add_test(NAME all_registered_tests COMMAND vc_tests)
