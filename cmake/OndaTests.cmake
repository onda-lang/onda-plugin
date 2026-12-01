# Releases run core/native; optional groups and channel layouts are available
# through manual CI runs and locally.
function(onda_add_test name group)
    add_test(NAME ${name} COMMAND ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS "${group}" TIMEOUT 180)
endfunction()

onda_add_test(onda_sdk_archive_tests core
    "${CMAKE_COMMAND}" "-DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/sdk-archive-tests"
    "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/SdkArchiveTests.cmake")
onda_add_test(onda_gpu_ui_library_tests core
    "${CMAKE_COMMAND}" "-DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/gpu-ui-library-tests"
    "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/GpuUiLibraryTests.cmake")

find_package(Threads REQUIRED)
if(WIN32)
    get_filename_component(ONDA_LINKER_DIRECTORY "${CMAKE_LINKER}" DIRECTORY)
    find_program(ONDA_SYMBOL_TOOL NAMES dumpbin
        HINTS "${ONDA_LINKER_DIRECTORY}" REQUIRED)
else()
    set(ONDA_SYMBOL_TOOL "${CMAKE_NM}")
endif()
onda_add_test(onda_plugin_symbols_tests core
    "${CMAKE_COMMAND}" "-DSYSTEM_NAME=${CMAKE_SYSTEM_NAME}"
    "-DSYMBOL_TOOL=${ONDA_SYMBOL_TOOL}"
    "-DSYNTH_MODULE=$<TARGET_FILE:OndaSynth_VST3>"
    "-DFX_MODULE=$<TARGET_FILE:OndaFX_VST3>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/PluginSymbols.cmake")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    onda_add_test(onda_channel_layout_script_tests core
        bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/ChannelLayoutTests.sh")
endif()
foreach(channels IN ITEMS 1 2 8 64)
    set(target onda_scope_capture_${channels}_tests)
    add_executable(${target} tests/ScopeCaptureTests.cpp)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_include_directories(${target} PRIVATE src)
    target_compile_definitions(${target} PRIVATE
        ONDA_PLUGIN_INPUT_CHANNELS=0 ONDA_PLUGIN_CONTROL_INPUTS=0
        ONDA_PLUGIN_OUTPUT_CHANNELS=${channels})
    onda_add_test(${target} core ${target})
endforeach()

juce_add_console_app(onda_gpu_ui_tests)
set_target_properties(onda_gpu_ui_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(onda_gpu_ui_tests PRIVATE tests/GpuViewTests.cpp)
onda_add_gpu_view(onda_gpu_ui_tests)
target_compile_features(onda_gpu_ui_tests PRIVATE cxx_std_20)
target_include_directories(onda_gpu_ui_tests PRIVATE src "${ONDA_SDK_ROOT}/include")
target_compile_definitions(onda_gpu_ui_tests PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_USE_CURL=0
    ONDA_GPU_UI_LIBRARY_NAME="${ONDA_GPU_UI_LIBRARY_NAME}"
    ONDA_GPU_UI_FIXTURE="${ONDA_RELEASE_SOURCE_DIR}/ui/gpu/fixtures/panels.json")
target_link_libraries(onda_gpu_ui_tests PRIVATE juce::juce_gui_basics juce::juce_recommended_config_flags)
onda_add_test(onda_gpu_ui_tests native onda_gpu_ui_tests)
onda_add_test(onda_gpu_keyboard_tests core onda_gpu_ui_tests --keyboard)
onda_add_test(onda_gpu_drag_profile performance onda_gpu_ui_tests --drag-profile)
set_tests_properties(onda_gpu_ui_tests onda_gpu_drag_profile PROPERTIES
    ENVIRONMENT "ONDA_GPU_UI_LIBRARY=${ONDA_GPU_UI_LIBRARY}")
add_executable(onda_watcher_tests tests/FilesystemWatcherTests.cpp src/FilesystemWatcher.cpp)
target_compile_features(onda_watcher_tests PRIVATE cxx_std_20)
target_include_directories(onda_watcher_tests PRIVATE src)
target_link_libraries(onda_watcher_tests PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(onda_watcher_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(onda_watcher_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()
onda_add_test(onda_watcher_tests native onda_watcher_tests)

add_executable(onda_example_tests tests/ExampleTests.cpp)
target_compile_features(onda_example_tests PRIVATE cxx_std_20)
target_compile_definitions(onda_example_tests PRIVATE
    ONDA_PLUGIN_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
target_link_libraries(onda_example_tests PRIVATE onda_plugin_engine)
if(MSVC)
    target_compile_options(onda_example_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(onda_example_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()
if(ONDA_PLUGIN_INPUT_CHANNELS EQUAL 2 AND
        ONDA_PLUGIN_OUTPUT_CHANNELS EQUAL 2)
    onda_add_test(onda_example_tests core onda_example_tests)
endif()

add_executable(onda_plugin_tests tests/EngineTests.cpp tests/ParameterArrayTests.cpp tests/BufferBindingTests.cpp)
target_compile_features(onda_plugin_tests PRIVATE cxx_std_20)
target_link_libraries(onda_plugin_tests PRIVATE
    onda_plugin_engine
    juce::juce_audio_formats
)
onda_treat_juce_headers_as_system(onda_plugin_tests)
if(MSVC)
    target_compile_options(onda_plugin_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(onda_plugin_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()
if(ONDA_PLUGIN_INPUT_CHANNELS EQUAL 2 AND
        ONDA_PLUGIN_OUTPUT_CHANNELS EQUAL 2)
    onda_add_test(onda_plugin_tests core onda_plugin_tests --group core)
    onda_add_test(onda_filesystem_tests native onda_plugin_tests --group native)
    # Ancestor moves and POSIX symlink replacement are excluded on Windows.
    if(NOT WIN32)
        onda_add_test(onda_filesystem_extended_tests extended onda_plugin_tests --group extended)
    endif()
endif()

add_executable(onda_buffer_cache_tests tests/BufferCacheTests.cpp)
target_compile_features(onda_buffer_cache_tests PRIVATE cxx_std_20)
target_link_libraries(onda_buffer_cache_tests PRIVATE
    onda_plugin_engine juce::juce_audio_formats)
onda_treat_juce_headers_as_system(onda_buffer_cache_tests)
if(MSVC)
    target_compile_options(onda_buffer_cache_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(onda_buffer_cache_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()
if(ONDA_PLUGIN_INPUT_CHANNELS EQUAL 2 AND
        ONDA_PLUGIN_OUTPUT_CHANNELS EQUAL 2)
    onda_add_test(onda_buffer_cache_tests core onda_buffer_cache_tests)
endif()

juce_add_console_app(onda_processor_tests)
set_target_properties(onda_processor_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(onda_processor_tests PRIVATE
    tests/ProcessorTests.cpp
    tests/NativeEditorTests.cpp
    tests/RealtimeAudit.cpp
    tests/RealtimeAuditTests.cpp
    tests/BypassTests.cpp
    tests/LatencyTests.cpp
    tests/BlockProcessingTests.cpp
    tests/AudioFpTests.cpp
    tests/PayloadLayoutTests.cpp
    tests/RunSettingsTests.cpp
    tests/UnboundBufferTests.cpp
    tests/BufferBindingProcessorTests.cpp
    tests/ParameterArrayProcessorTests.cpp
    tests/AutomationSeedingTests.cpp
    tests/ScratchHandoffTests.cpp
    tests/ControlInputTests.cpp
    tests/ControlAutomationTests.cpp
    tests/ControlRenderingTests.cpp
    tests/InputControlEditorTests.cpp
    tests/UnrangedParameterTests.cpp
    tests/ParameterLifecycleTests.cpp
    tests/ParameterDefaultTests.cpp
    tests/EnumParameterTests.cpp
    src/Editor.cpp
    src/Editor.h
    src/JucePath.h
    src/HostParameter.h
    src/Processor.cpp
    src/Processor.h
    src/RunViewHost.cpp
    src/RunViewHost.h
    src/Vst3Automation.cpp
    src/Vst3Automation.h
    src/SpscQueue.h
)
target_compile_features(onda_processor_tests PRIVATE cxx_std_20)
target_sources(onda_processor_tests PRIVATE tests/GpuEditorTests.cpp)
onda_add_gpu_view(onda_processor_tests)
target_include_directories(onda_processor_tests PRIVATE "${ONDA_SDK_ROOT}/include")
target_compile_definitions(onda_processor_tests PRIVATE
    ONDA_GPU_UI_LIBRARY_NAME="${ONDA_GPU_UI_LIBRARY_NAME}")
onda_add_test(onda_gpu_editor_tests native onda_processor_tests --group gpu)
set_tests_properties(onda_gpu_editor_tests PROPERTIES
    ENVIRONMENT "ONDA_GPU_UI_LIBRARY=${ONDA_GPU_UI_LIBRARY}")
if(NOT MSVC)
    set_source_files_properties(tests/RealtimeAuditTests.cpp PROPERTIES
        COMPILE_OPTIONS "-fno-builtin;$<$<CXX_COMPILER_ID:Clang,AppleClang>:-fsized-deallocation>")
endif()
target_link_libraries(onda_processor_tests PRIVATE
    onda_plugin_engine
    juce::juce_audio_processors
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)
onda_treat_juce_headers_as_system(onda_processor_tests)
target_compile_definitions(onda_processor_tests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_AU=0
    ONDA_TEST_SYNTH_MODULE="$<TARGET_FILE:OndaSynth_VST3>"
    ONDA_TEST_EFFECT_MODULE="$<TARGET_FILE:OndaFX_VST3>"
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_VST3_CAN_REPLACE_VST2=0
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(onda_processor_tests PRIVATE
        "-Wl,--wrap=pthread_mutex_lock"
        "-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free"
        "-Wl,--wrap=aligned_alloc,--wrap=posix_memalign,--wrap=memalign,--wrap=valloc,--wrap=pvalloc"
        "-Wl,--wrap=reallocarray,--wrap=strdup,--wrap=strndup"
        "-Wl,--wrap=free_sized,--wrap=free_aligned_sized")
endif()
if(MSVC)
    target_compile_options(onda_processor_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(onda_processor_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # The test intentionally pairs malloc/free in replacement
        # new/delete operators so it can audit real-time allocations.
        target_compile_options(onda_processor_tests PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-Wno-mismatched-new-delete>)
    endif()
endif()
if(ONDA_PLUGIN_INPUT_CHANNELS EQUAL 2 AND
        ONDA_PLUGIN_OUTPUT_CHANNELS EQUAL 2)
    onda_add_test(onda_processor_tests core onda_processor_tests --group core)
    onda_add_test(onda_native_editor_tests native onda_processor_tests --group native)
    set_tests_properties(onda_native_editor_tests PROPERTIES
        ENVIRONMENT "ONDA_GPU_UI_LIBRARY=${ONDA_GPU_UI_LIBRARY}")
    onda_add_test(onda_processor_stress_tests extended onda_processor_tests --group extended)
else()
    onda_add_test(onda_realtime_audit_instrumentation_tests core onda_processor_tests RealtimeAuditInstrumentation)
    onda_add_test(onda_audio_thread_fp_tests core onda_processor_tests AudioThreadFpMode)
    onda_add_test(onda_event_payload_layout_tests core onda_processor_tests EventPayloadLayout)
    onda_add_test(onda_bypass_transition_tests core onda_processor_tests BypassTransitions)
    onda_add_test(onda_latency_reporting_tests core onda_processor_tests LatencyReporting)
    onda_add_test(onda_latency_bypass_tests core onda_processor_tests LatencyCompensatedBypass)
    onda_add_test(onda_callback_processing_tests core onda_processor_tests CallbackProcessing)
    onda_add_test(onda_callback_smoothing_tests core onda_processor_tests CallbackSmoothing)
    onda_add_test(onda_control_input_tests core onda_processor_tests ControlInputs)
    onda_add_test(onda_parameter_array_processor_tests core onda_processor_tests ParameterArrayProcessor)
    onda_add_test(onda_unbound_buffer_tests core onda_processor_tests UnboundBuffers)
    onda_add_test(onda_input_control_editor_tests core onda_processor_tests InputControlEditor)
    onda_add_test(onda_unranged_parameter_tests core onda_processor_tests UnrangedParameters)
    onda_add_test(onda_control_automation_tests core onda_processor_tests ControlAutomation)
    onda_add_test(onda_control_rendering_tests core onda_processor_tests ControlRendering)
    onda_add_test(onda_new_control_default_tests core onda_processor_tests NewControlDefaults)
    onda_add_test(onda_parameter_endpoint_precision_tests core onda_processor_tests ParameterEndpointPrecision)
    onda_add_test(onda_parameter_default_precision_tests core onda_processor_tests ParameterDefaultPrecision)
    onda_add_test(onda_control_endpoint_precision_tests core onda_processor_tests ControlEndpointPrecision)
    onda_add_test(onda_control_default_precision_tests core onda_processor_tests ControlDefaultPrecision)
    onda_add_test(onda_seed_notification_thread_tests core onda_processor_tests SeedNotificationThreads)
    onda_add_test(onda_parameter_default_notification_tests core onda_processor_tests ParameterDefaultNotifications)
    onda_add_test(onda_enum_parameter_tests core onda_processor_tests EnumParameters)
    onda_add_test(onda_enum_event_tests core onda_processor_tests EnumEventMetadata)
    onda_add_test(onda_automation_after_unload_tests core onda_processor_tests AutomationAfterUnload)
    onda_add_test(onda_automation_flush_after_unload_tests core onda_processor_tests AutomationFlushAfterUnload)
    onda_add_test(onda_automation_flush_after_fault_tests core onda_processor_tests AutomationFlushAfterFault)
    onda_add_test(onda_automation_echo_work_tests core onda_processor_tests AutomationEchoWork)
    onda_add_test(onda_unloaded_endpoint_precision_tests core onda_processor_tests UnloadedEndpointPrecision)
    onda_add_test(onda_unloaded_default_precision_tests core onda_processor_tests UnloadedDefaultPrecision)
endif()

add_executable(onda_vst3_smoke
    tests/Vst3Smoke.cpp
    tests/Vst3AutomationTests.cpp
    tests/Vst3EnumTests.cpp
    tests/Vst3InputTests.cpp
)
target_include_directories(onda_vst3_smoke PRIVATE src)
target_compile_features(onda_vst3_smoke PRIVATE cxx_std_20)
target_link_libraries(onda_vst3_smoke PRIVATE
    juce::juce_audio_processors_headless
    juce::juce_recommended_config_flags
    Threads::Threads
    ${CMAKE_DL_LIBS}
)
onda_treat_juce_headers_as_system(onda_vst3_smoke)
target_compile_definitions(onda_vst3_smoke PRIVATE
    ONDA_GPU_UI_LIBRARY_NAME="${ONDA_GPU_UI_LIBRARY_NAME}"
    ONDA_PLUGIN_VERSION="${PROJECT_VERSION}"
    ONDA_PLUGIN_INPUT_CHANNELS=${ONDA_PLUGIN_INPUT_CHANNELS}
    ONDA_PLUGIN_CONTROL_INPUTS=${ONDA_PLUGIN_CONTROL_INPUTS}
    ONDA_PLUGIN_OUTPUT_CHANNELS=${ONDA_PLUGIN_OUTPUT_CHANNELS}
    ONDA_PLUGIN_PARAMETER_SLOTS=${ONDA_PLUGIN_PARAMETER_SLOTS}
    JUCE_PLUGINHOST_AU=0
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_USE_CURL=0
)
if(MSVC)
    target_compile_options(onda_vst3_smoke PRIVATE /W4 /permissive-)
else()
    target_compile_options(onda_vst3_smoke PRIVATE
        -Wall -Wextra -Wpedantic)
endif()
add_dependencies(onda_vst3_smoke
    OndaSynth_VST3
    OndaFX_VST3
)
set(onda_vst3_smoke_command
    onda_vst3_smoke
    "$<TARGET_FILE:OndaSynth_VST3>"
    "$<TARGET_FILE:OndaFX_VST3>"
)
onda_add_test(onda_vst3_smoke core ${onda_vst3_smoke_command})
set_tests_properties(onda_vst3_smoke PROPERTIES ENVIRONMENT_MODIFICATION
    "LD_PRELOAD=unset:;ONDA_REQUIRE_VST3_AUDIT=unset:")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND ONDA_PLUGIN_BUILD_VST3_AUDIT)
    add_library(onda_vst3_realtime_audit SHARED tests/Vst3RealtimeAudit.cpp)
    target_compile_features(onda_vst3_realtime_audit PRIVATE cxx_std_20)
    # This library is preloaded. Access its TLS without re-entering the
    # loader, which can call our allocation interceptors while updating TLS.
    target_compile_options(onda_vst3_realtime_audit PRIVATE
        -ftls-model=initial-exec -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    target_link_libraries(onda_vst3_realtime_audit PRIVATE ${CMAKE_DL_LIBS})
    add_executable(onda_vst3_realtime_audit_tests tests/Vst3RealtimeAuditTests.cpp)
    target_compile_features(onda_vst3_realtime_audit_tests PRIVATE cxx_std_20)
    # These tests deliberately observe allocator calls, including pairs
    # that the compiler could otherwise eliminate as unused allocations.
    target_compile_options(onda_vst3_realtime_audit_tests PRIVATE
        -fno-builtin $<$<CXX_COMPILER_ID:Clang,AppleClang>:-fsized-deallocation>
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    target_link_libraries(onda_vst3_realtime_audit_tests PRIVATE
        onda_vst3_realtime_audit Threads::Threads ${CMAKE_DL_LIBS})
    add_dependencies(onda_vst3_realtime_audit_tests OndaSynth_VST3)
    onda_add_test(onda_vst3_realtime_audit_tests audit
        onda_vst3_realtime_audit_tests "$<TARGET_FILE:OndaSynth_VST3>")
    onda_add_test(onda_vst3_realtime audit ${onda_vst3_smoke_command})
    # Validate the measuring tool first. A broken auditor must fail its own
    # test and prevent a misleading verdict about plugin callbacks.
    set_tests_properties(onda_vst3_realtime_audit_tests PROPERTIES
        FIXTURES_SETUP onda_vst3_auditor)
    set_tests_properties(onda_vst3_realtime PROPERTIES
        FIXTURES_REQUIRED onda_vst3_auditor)
    set_tests_properties(onda_vst3_realtime onda_vst3_realtime_audit_tests PROPERTIES ENVIRONMENT
        "LD_PRELOAD=$<TARGET_FILE:onda_vst3_realtime_audit>;ONDA_REQUIRE_VST3_AUDIT=1")
endif()

if(ONDA_VST3_VALIDATOR)
    if(NOT EXISTS "${ONDA_VST3_VALIDATOR}")
        message(FATAL_ERROR
            "ONDA_VST3_VALIDATOR does not exist: ${ONDA_VST3_VALIDATOR}")
    endif()
    onda_add_test(onda_vst3_validator_instrument core
        "${ONDA_VST3_VALIDATOR}" -q
            "${CMAKE_CURRENT_BINARY_DIR}/OndaSynth_artefacts/$<CONFIG>/VST3/OndaSynth.vst3"
    )
    onda_add_test(onda_vst3_validator_effect core
        "${ONDA_VST3_VALIDATOR}" -q
            "${CMAKE_CURRENT_BINARY_DIR}/OndaFX_artefacts/$<CONFIG>/VST3/OndaFX.vst3"
    )
endif()
add_dependencies(onda_processor_tests OndaSynth_VST3 OndaFX_VST3)
