cmake_minimum_required(VERSION 3.24)
# Apple Silicon only, macOS 15 and later. Set before project() so every target (driver included) is arm64.
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Zero Hijack supports Apple Silicon only" FORCE)
project(ZeroHijack LANGUAGES C CXX OBJC OBJCXX)

set(ZH_VERSION 0.1.0)
# Where the app looks for the latest-version file (a small JSON: version, url, sha256, notes). Empty: no update check.
set(ZH_UPDATE_URL "" CACHE STRING "HTTPS URL of the releases manifest")
# Where users are sent for help. Empty hides the entry.
# SHA-1 of the certificate that signs the app. The driver only accepts an attach from an app signed with it.
set(ZH_APP_CERT_SHA1 "" CACHE STRING "SHA-1 of the app's signing certificate (written into the driver)")
option(ZH_BUILD_TESTS "Build the unit tests" ON)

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

endif()

# Used by Tools/measure.sh (added latency against playing straight into the interface).
add_executable(latency-probe Tools/latency-probe/main.cpp)
target_link_libraries(latency-probe PRIVATE "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation")
target_compile_options(latency-probe PRIVATE -Wall -Wextra)

# The virtual device: an AudioServerPlugIn bundle that coreaudiod loads from /Library/Audio/Plug-Ins/HAL.
add_library(ZeroHijackDriver MODULE Source/driver/ZeroHijackDriver.cpp)
target_include_directories(ZeroHijackDriver PRIVATE Source)
target_link_libraries(ZeroHijackDriver PRIVATE "-framework CoreAudio" "-framework CoreFoundation" "-framework Security")
target_compile_options(ZeroHijackDriver PRIVATE -Wall -Wextra -fvisibility=hidden)
set_target_properties(ZeroHijackDriver PROPERTIES
    BUNDLE TRUE
    BUNDLE_EXTENSION driver
    OUTPUT_NAME ZeroHijack
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/Source/driver/Info.plist.in
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${ZH_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${ZH_VERSION}
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER com.zerohijack.driver)
# The code requirement the driver holds the app to. Written here when the certificate is known; Tools/sign.sh writes it
# for local builds, from the identity it signs with.
if(ZH_APP_CERT_SHA1)
  add_custom_command(TARGET ZeroHijackDriver POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:ZeroHijackDriver>/Resources"
      COMMAND ${CMAKE_COMMAND} -E echo "identifier \"com.zerohijack.app\" and certificate leaf = H\"${ZH_APP_CERT_SHA1}\"" > "$<TARGET_BUNDLE_CONTENT_DIR:ZeroHijackDriver>/Resources/AppRequirement.txt"
      VERBATIM)
endif()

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

# Checks of the installed driver, run by hand (see docs/VERIFICATION.md).
add_executable(attach-probe Tools/attach-probe/main.cpp)
target_link_libraries(attach-probe PRIVATE zh_link)
target_compile_options(attach-probe PRIVATE -Wall -Wextra)
add_executable(hal-probe Tools/hal-probe/main.cpp)
target_link_libraries(hal-probe PRIVATE "-framework CoreAudio" "-framework CoreFoundation")
target_compile_options(hal-probe PRIVATE -Wall -Wextra)

# ---------------------------------------------------------------- the app
# JUCE 8 is not part of the repository: use a local copy in ThirdParty/JUCE if there is one, otherwise fetch it.
if(EXISTS ${CMAKE_SOURCE_DIR}/ThirdParty/JUCE/CMakeLists.txt AND NOT ZH_FETCH_JUCE)
    add_subdirectory(ThirdParty/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 91ad83ae34a81e0833b1a2b0866f54846370ae53   # 8.0.15; a commit, because a tag can be moved
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_gui_app(ZeroHijackApp
    PRODUCT_NAME "Zero Hijack"
    BUNDLE_ID com.zerohijack.app
    VERSION ${ZH_VERSION}
    COMPANY_NAME "Zero Hijack"
    ICON_BIG Resources/Icon/AppIcon.png
    PLIST_TO_MERGE "<plist><dict><key>NSDocumentsFolderUsageDescription</key><string>Some plug-ins keep their presets or licences in Documents.</string><key>NSMicrophoneUsageDescription</key><string>Zero Hijack processes the inputs you add, such as a microphone, through their plug-ins.</string><key>NSBluetoothAlwaysUsageDescription</key><string>Zero Hijack connects your Bluetooth headphones when you choose them as the output.</string><key>CFBundleLocalizations</key><array><string>en</string><string>es</string></array><key>CFBundleDevelopmentRegion</key><string>en</string></dict></plist>")

# Schibsted Grotesk and Spline Sans Mono (SIL Open Font License, Resources/Fonts/OFL-*.txt), embedded.
juce_add_binary_data(ZHFonts SOURCES
    Resources/Fonts/SchibstedGrotesk-Regular.ttf Resources/Fonts/SchibstedGrotesk-Medium.ttf Resources/Fonts/SchibstedGrotesk-SemiBold.ttf Resources/Fonts/SchibstedGrotesk-Bold.ttf
    Resources/Fonts/SplineSansMono-Light.ttf Resources/Fonts/SplineSansMono-Regular.ttf Resources/Fonts/SplineSansMono-Medium.ttf Resources/Fonts/SplineSansMono-SemiBold.ttf)

# Shortcuts actions are App Intents, which only Swift can declare; Xcode extracts their metadata into the bundle.
enable_language(Swift)
# English is the development language (the App Intents texts in Intents.swift are English); Spanish translates them.
set(ZH_STRINGS Resources/es.lproj/Localizable.strings Resources/en.lproj/InfoPlist.strings Resources/es.lproj/InfoPlist.strings)
set_source_files_properties(Resources/es.lproj/Localizable.strings Resources/es.lproj/InfoPlist.strings PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(Resources/en.lproj/InfoPlist.strings PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

target_sources(ZeroHijackApp PRIVATE
    Source/intents/Intents.swift Source/intents/IntentsBridge.cpp ${ZH_STRINGS}
    Source/app/Main.cpp Source/app/Core.cpp Source/app/Strings.cpp Source/app/StateMigration.cpp
    Source/engine/Chain.cpp Source/engine/Engine.cpp
    Source/hosting/PluginHost.cpp Source/plugins/BuiltIn.cpp Source/plugins/eq/EqPlugin.cpp
    Source/platform/Platform.mm Source/platform/StatusItem.mm
    Source/ui/MainView.cpp Source/ui/Console.cpp Source/ui/Setup.cpp Source/ui/Settings.cpp Source/ui/Matrix.cpp Source/ui/Browser.cpp Source/ui/Tray.cpp Source/ui/Look.cpp)
target_include_directories(ZeroHijackApp PRIVATE Source)
target_compile_definitions(ZeroHijackApp PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_PLUGINHOST_AU=1 JUCE_PLUGINHOST_VST3=1
    JUCE_DISPLAY_SPLASH_SCREEN=0 JUCE_REPORT_APP_USAGE=0
    JUCE_APPLICATION_NAME_STRING="Zero Hijack" JUCE_APPLICATION_VERSION_STRING="${ZH_VERSION}"
    ZH_UPDATE_URL="${ZH_UPDATE_URL}")
target_link_libraries(ZeroHijackApp PRIVATE
    zh_link ZHFonts
    juce::juce_gui_extra juce::juce_audio_processors juce::juce_audio_basics
    juce::juce_recommended_config_flags
    "-framework CoreAudio" "-framework CoreAudioKit" "-framework ServiceManagement" "-framework AppKit" "-framework AppIntents"
    "-framework IOBluetooth" "-framework CoreBluetooth")
set_source_files_properties(Source/platform/StatusItem.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

# The app carries the driver (Settings › Advanced installs it from here) and the login agent that relaunches it.
add_dependencies(ZeroHijackApp ZeroHijackDriver)
set(ZH_LEGAL Resources/Legal/EULA.txt Resources/Legal/PRIVACY.txt Resources/Legal/THIRD-PARTY.txt Resources/Legal/OFL.txt)
target_sources(ZeroHijackApp PRIVATE ${ZH_LEGAL})
set_source_files_properties(${ZH_LEGAL} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
add_custom_command(TARGET ZeroHijackApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E remove_directory "$<TARGET_BUNDLE_CONTENT_DIR:ZeroHijackApp>/Resources/ZeroHijack.driver"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:ZeroHijackDriver>" "$<TARGET_BUNDLE_CONTENT_DIR:ZeroHijackApp>/Resources/ZeroHijack.driver"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:ZeroHijackApp>/Library/LaunchAgents"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/Resources/Agent/com.zerohijack.app.agent.plist" "$<TARGET_BUNDLE_CONTENT_DIR:ZeroHijackApp>/Library/LaunchAgents/"
    VERBATIM)
set_target_properties(ZeroHijackApp PROPERTIES
    XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
    XCODE_ATTRIBUTE_SWIFT_VERSION 5.0
    XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER "${CMAKE_SOURCE_DIR}/Source/intents/IntentsBridge.h"
    XCODE_ATTRIBUTE_DEVELOPMENT_LANGUAGE en
    XCODE_ATTRIBUTE_LOCALIZATION_PREFERS_STRING_CATALOGS NO)

# ---------------------------------------------------------------- tests
# Unit tests of the logic with no audio hardware in it (latency arithmetic, the safety tuner, state migration,
# formatting). Run with:  ctest --test-dir build -C Release
if(ZH_BUILD_TESTS)
  enable_testing()
  juce_add_console_app(ZeroHijackTests PRODUCT_NAME "ZeroHijackTests" VERSION ${ZH_VERSION})
  target_sources(ZeroHijackTests PRIVATE Tests/Tests.cpp Source/app/StateMigration.cpp)
  target_include_directories(ZeroHijackTests PRIVATE Source)
  target_compile_definitions(ZeroHijackTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(ZeroHijackTests PRIVATE juce::juce_core juce::juce_recommended_config_flags)
  add_test(NAME unit COMMAND ZeroHijackTests)
  add_test(NAME l10n COMMAND python3 ${CMAKE_SOURCE_DIR}/Tools/l10n/check.py WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()
