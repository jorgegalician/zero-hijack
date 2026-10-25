cmake_minimum_required(VERSION 3.24)
project(ZeroHijack LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The tap-based capture path (superseded by the driver, ~78 ms): kept only as a reference, not built by default.
option(ZH_FETCH_JUCE "Download JUCE even if ThirdParty/JUCE exists" OFF)
option(ZH_BUILD_LEGACY_TAP "Build the tap prototype" OFF)
if(ZH_BUILD_LEGACY_TAP)
  # Tap + aggregate device: the only code that depends on macOS' process-tap API.
  add_library(zh_capture STATIC Source/capture/TapCapture.mm)
  target_include_directories(zh_capture PUBLIC Source)
  target_compile_options(zh_capture PRIVATE -fobjc-arc -Wall -Wextra)
  target_link_libraries(zh_capture PUBLIC "-framework CoreAudio" "-framework CoreFoundation" "-framework Foundation")

  # A bundle with NSAudioCaptureUsageDescription is its own TCC client: run from a terminal, the tap is
  # attributed to the terminal, which has no usage string, so macOS never prompts and the tap reads silence.
  add_executable(capture-proto MACOSX_BUNDLE Tools/capture-proto/main.cpp)
  set_target_properties(capture-proto PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/Source/Info.plist.in
      MACOSX_BUNDLE_GUI_IDENTIFIER com.zerohijack.capture-proto
      MACOSX_BUNDLE_BUNDLE_NAME capture-proto)
  target_link_libraries(capture-proto PRIVATE zh_capture)
  target_compile_options(capture-proto PRIVATE -Wall -Wextra)

  add_executable(latency-probe Tools/latency-probe/main.cpp)
  target_link_libraries(latency-probe PRIVATE "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation")
  target_compile_options(latency-probe PRIVATE -Wall -Wextra)

endif()

# The virtual device: an AudioServerPlugIn bundle that coreaudiod loads from /Library/Audio/Plug-Ins/HAL.
add_library(ZeroHijackDriver MODULE Source/driver/ZeroHijackDriver.cpp)
target_include_directories(ZeroHijackDriver PRIVATE Source)
target_link_libraries(ZeroHijackDriver PRIVATE "-framework CoreAudio" "-framework CoreFoundation")
target_compile_options(ZeroHijackDriver PRIVATE -Wall -Wextra -fvisibility=hidden)
set_target_properties(ZeroHijackDriver PROPERTIES
    BUNDLE TRUE
    BUNDLE_EXTENSION driver
    OUTPUT_NAME ZeroHijack
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/Source/driver/Info.plist.in
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER com.zerohijack.driver)

add_library(zh_link STATIC Source/link/DriverLink.cpp)
target_include_directories(zh_link PUBLIC Source)
target_compile_options(zh_link PRIVATE -Wall -Wextra)

# Same reasoning as capture-proto: a bundle so it is its own client, with a usage string for the input side.
add_executable(vdev-proto MACOSX_BUNDLE Tools/vdev-proto/main.cpp)
target_link_libraries(vdev-proto PRIVATE zh_link "-framework CoreAudio" "-framework CoreFoundation")
set_target_properties(vdev-proto PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/Source/Info.plist.in
    MACOSX_BUNDLE_GUI_IDENTIFIER com.zerohijack.vdev-proto
    MACOSX_BUNDLE_BUNDLE_NAME vdev-proto)
target_compile_options(vdev-proto PRIVATE -Wall -Wextra)

# ---------------------------------------------------------------- the app
# JUCE 8 is not part of the repository: use a local copy in ThirdParty/JUCE if there is one, otherwise fetch it.
if(EXISTS ${CMAKE_SOURCE_DIR}/ThirdParty/JUCE/CMakeLists.txt AND NOT ZH_FETCH_JUCE)
    add_subdirectory(ThirdParty/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.15
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_gui_app(ZeroHijackApp
    PRODUCT_NAME "Zero Hijack"
    BUNDLE_ID com.zerohijack.app
    VERSION 0.1.0
    COMPANY_NAME "Zero Hijack"
    ICON_BIG Resources/Icon/AppIcon.png
    PLIST_TO_MERGE "<plist><dict><key>NSDocumentsFolderUsageDescription</key><string>Algunos plugins guardan sus presets o licencias en Documentos.</string></dict></plist>")

# Geist and Geist Mono (SIL Open Font License, Resources/Fonts/OFL.txt), embedded.
juce_add_binary_data(ZHFonts SOURCES
    Resources/Fonts/Geist-Regular.ttf Resources/Fonts/Geist-Medium.ttf Resources/Fonts/Geist-SemiBold.ttf Resources/Fonts/Geist-Bold.ttf
    Resources/Fonts/GeistMono-Regular.ttf Resources/Fonts/GeistMono-Medium.ttf Resources/Fonts/GeistMono-SemiBold.ttf)

# Shortcuts actions are App Intents, which only Swift can declare; Xcode extracts their metadata into the bundle.
enable_language(Swift)
set(ZH_STRINGS Resources/en.lproj/Localizable.strings Resources/es.lproj/Localizable.strings)
set_source_files_properties(Resources/en.lproj/Localizable.strings PROPERTIES MACOSX_PACKAGE_LOCATION Resources/en.lproj)
set_source_files_properties(Resources/es.lproj/Localizable.strings PROPERTIES MACOSX_PACKAGE_LOCATION Resources/es.lproj)

target_sources(ZeroHijackApp PRIVATE
    Source/intents/Intents.swift Source/intents/IntentsBridge.cpp ${ZH_STRINGS}
    Source/app/Main.cpp Source/app/Core.cpp
    Source/engine/Chain.cpp Source/engine/Engine.cpp
    Source/hosting/PluginHost.cpp
    Source/control/HttpServer.cpp
    Source/platform/Platform.mm Source/platform/StatusItem.mm
    Source/ui/MainView.cpp Source/ui/Settings.cpp Source/ui/Browser.cpp Source/ui/Tray.cpp Source/ui/Look.cpp)
target_include_directories(ZeroHijackApp PRIVATE Source)
target_compile_definitions(ZeroHijackApp PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_PLUGINHOST_AU=1 JUCE_PLUGINHOST_VST3=1
    JUCE_DISPLAY_SPLASH_SCREEN=0 JUCE_REPORT_APP_USAGE=0
    JUCE_APPLICATION_NAME_STRING="Zero Hijack" JUCE_APPLICATION_VERSION_STRING="0.1.0")
target_link_libraries(ZeroHijackApp PRIVATE
    zh_link ZHFonts
    juce::juce_gui_extra juce::juce_audio_processors juce::juce_audio_basics
    juce::juce_recommended_config_flags
    "-framework CoreAudio" "-framework CoreAudioKit" "-framework ServiceManagement" "-framework AppKit" "-framework AppIntents")
set_source_files_properties(Source/platform/StatusItem.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
set_target_properties(ZeroHijackApp PROPERTIES
    XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
    XCODE_ATTRIBUTE_SWIFT_VERSION 5.0
    XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER "${CMAKE_SOURCE_DIR}/Source/intents/IntentsBridge.h"
    XCODE_ATTRIBUTE_DEVELOPMENT_LANGUAGE es
    XCODE_ATTRIBUTE_LOCALIZATION_PREFERS_STRING_CATALOGS NO)
