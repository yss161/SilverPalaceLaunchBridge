cmake_minimum_required(VERSION 3.24)
project(SilverPalaceLaunchBridge VERSION 1.1.0 LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "SilverPalaceLaunchBridge only builds on Windows.")
endif()

function(configure_bridge_target target)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc /utf-8 /MP)
    target_link_options(${target} PRIVATE /MANIFEST:NO)
    target_link_libraries(${target} PRIVATE ole32 oleaut32 dbghelp shell32 version user32 gdi32 advapi32)
    set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endfunction()

add_executable(SilverPalaceLaunchBridge WIN32 src/main.cpp src/app.rc)
configure_bridge_target(SilverPalaceLaunchBridge)

add_executable(SilverPalaceLaunchBridgeTestHost WIN32 src/main.cpp src/app.rc)
target_compile_definitions(SilverPalaceLaunchBridgeTestHost PRIVATE SPLB_TEST_BUILD)
configure_bridge_target(SilverPalaceLaunchBridgeTestHost)

install(TARGETS SilverPalaceLaunchBridge RUNTIME DESTINATION .)