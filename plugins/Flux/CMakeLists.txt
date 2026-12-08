juce_add_plugin(Flux
    COMPANY_NAME "Homebrew"
    PLUGIN_MANUFACTURER_CODE Hmbr
    PLUGIN_CODE Flux
    FORMATS VST3 Standalone
    PRODUCT_NAME "Flux"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx)

target_sources(Flux PRIVATE Source/PluginProcessor.cpp)

target_compile_definitions(Flux PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(Flux
    PRIVATE
        synth_shared
        juce::juce_dsp
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Beat Pad drum sounds reuse Nona's voice models.
target_include_directories(Flux PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../Nona/Source)
