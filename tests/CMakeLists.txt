# Core tests: vc_core only (no GUI, no audio devices). Runs on Linux and Windows.

add_executable(vc_tests
  TestMain.cpp
  AllocationGuard.cpp
  test_core.cpp
  test_graph.cpp
  test_persistence.cpp
)
target_link_libraries(vc_tests PRIVATE VoiceChanger::vc_core)
target_include_directories(vc_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(vc_tests PRIVATE VC_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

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
  device_mode_policy_prefers_fast_shared
  default_microphone_skips_virtual_cables_and_loopback
  device_open_attempts_fall_back_to_shared_mode
  device_really_open_check_catches_created_but_unopened
  input_health_advice_names_the_windows_fixes
  input_health_detects_silent_and_missing_microphones
  level_meter_health_reader_is_independent
  offline_selftest_passes
  allocation_guard_detects_allocations
  realtime_path_does_not_allocate
  graph_stage_one_passthrough_is_bit_exact
  graph_linear_chain_runs_in_place_in_one_buffer
  graph_mono_input_is_duplicated_and_mono_output_downmixed
  graph_bypassed_node_is_skipped_and_reports_no_latency
  graph_branching_sums_paths_and_uses_critical_path_latency
  graph_json_round_trip
  global_bypass_suspends_effects_without_touching_their_own_state
  graph_cycles_and_invalid_graphs_are_rejected
  graph_plan_swap_and_processing_do_not_allocate
  eq_all_bands_off_is_bit_exact_and_returns_to_bit_exact
  eq_bands_shape_the_response
  eq_parameter_changes_are_smooth
  limiter_never_exceeds_ceiling
  mixer_mute_ramps_without_clicks
  graph_oversized_callback_is_chunked
  graph_concurrent_plan_swaps_are_safe
  settings_v1_file_from_phase1_migrates_to_current
  settings_v2_file_from_phase3_migrates_to_current
  settings_v3_file_from_alpha4_switches_to_fast_shared_mode
  settings_v2_round_trip_and_sanitising
  versioned_json_runs_migration_chain_and_handles_newer_files
  graph_file_round_trips_and_merges_into_current_chain
  graph_v1_file_from_phase2_migrates_eq_into_voice_effects
  voice_effects_add_remove_reorder_preserve_state_and_zero_latency
  live_parameter_edits_survive_save_and_reload
  theme_tokens_meet_contrast_rules
)

foreach(test_case IN LISTS VC_TEST_CASES)
  add_test(NAME ${test_case} COMMAND vc_tests ${test_case})
endforeach()

# Guard against a test being added to the source but not to the list above.
add_test(NAME all_registered_tests COMMAND vc_tests)
