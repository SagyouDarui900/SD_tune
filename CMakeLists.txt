cmake_minimum_required(VERSION 3.22)

project(SDTune VERSION 1.0.8)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()

add_subdirectory(JUCE)

juce_add_plugin(SDTune
    COMPANY_NAME "SD-Audio"
    PLUGIN_MANUFACTURER_CODE Sdau
    PLUGIN_CODE Sdtn
    FORMATS VST3
    PRODUCT_NAME "SD-Tune"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES "Fx" "Pitch Shift"
)

juce_add_binary_data(SDTune_Assets
    SOURCES
        Resources/Fonts/Audiowide-Regular.ttf
        Resources/Fonts/ShareTechMono-Regular.ttf
)

target_sources(SDTune PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h
    Source/dsp/DcBlocker.h
    Source/dsp/FactoryPresets.h
    Source/dsp/ScalePresets.h
    Source/dsp/PitchDetector.h
    Source/dsp/TargetResolver.h
    Source/dsp/PsolaVoice.h
    Source/dsp/SafetyLimiter.h
    Source/ui/RetroLookAndFeel.h
    Source/ui/PitchVisualizer.h
)

target_include_directories(SDTune PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Source
)

target_compile_definitions(SDTune
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

target_link_libraries(SDTune
    PRIVATE
        SDTune_Assets
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

# ------------------------------------------------------------------------------
# Unit Tests (Header-only DSP tests - zero external harness dependencies)
# ------------------------------------------------------------------------------
function(sdtune_add_dsp_test target_name source_file)
    add_executable(${target_name} ${source_file})
    target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Source)
    target_compile_features(${target_name} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

sdtune_add_dsp_test(PitchDetectorTest  Tests/PitchDetectorTest.cpp)
sdtune_add_dsp_test(TargetResolverTest Tests/TargetResolverTest.cpp)
sdtune_add_dsp_test(PsolaVoiceTest     Tests/PsolaVoiceTest.cpp)

# ------------------------------------------------------------------------------
# Integration Test (Full SDTuneAudioProcessor end-to-end verification)
# ------------------------------------------------------------------------------
juce_add_console_app(IntegrationTest PRODUCT_NAME "SDTune_IntegrationTest")

target_sources(IntegrationTest PRIVATE
    Tests/IntegrationTest.cpp
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h
)

target_include_directories(IntegrationTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Source
)

target_compile_definitions(IntegrationTest PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JucePlugin_Name="SD-Tune"
)

target_link_libraries(IntegrationTest
    PRIVATE
        SDTune_Assets
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

add_test(NAME IntegrationTest COMMAND IntegrationTest)
