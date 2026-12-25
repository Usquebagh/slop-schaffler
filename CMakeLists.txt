cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET 12.0 CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "") # Apple silicon and Intel
project(ShuffleCutter VERSION 1.2.0 LANGUAGES C CXX OBJC OBJCXX)
set(CMAKE_CXX_STANDARD 20)
add_subdirectory(JUCE EXCLUDE_FROM_ALL)

# Earlier names: "Shuffle Cutter", "Schaffel Slicer". The codes and bundle id must stay as they are:
# Live finds the plugin in saved sets by them.
juce_add_plugin(ShuffleCutter
    COMPANY_NAME "Lektroboy"
    BUNDLE_ID com.shufflecutter.plugin
    PLUGIN_MANUFACTURER_CODE Shuf
    PLUGIN_CODE Shc1
    FORMATS VST3
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    VST3_CATEGORIES Instrument Sampler
    COPY_PLUGIN_AFTER_BUILD FALSE
    PRODUCT_NAME "Slop Schaffler")

target_sources(ShuffleCutter PRIVATE Source/Processor.cpp Source/Editor.cpp)
target_include_directories(ShuffleCutter SYSTEM PUBLIC ThirdParty/signalsmith-stretch ThirdParty/linear/include)
target_compile_definitions(ShuffleCutter PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(ShuffleCutter
    PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

juce_add_console_app(PluginTests)
target_sources(PluginTests PRIVATE Tests/PluginTests.cpp)
target_link_libraries(PluginTests PRIVATE ShuffleCutter juce::juce_audio_utils)
