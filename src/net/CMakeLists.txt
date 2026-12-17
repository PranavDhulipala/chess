# chess_net: the online game's transport, MQTT (MQTT-C, third_party/mqtt-c)
# over a Qt WebSocket. Qt-side like ui; the session it serves is Qt-free.

find_package(Qt6 QUIET COMPONENTS WebSockets)
if(NOT TARGET Qt6::WebSockets)
    message(STATUS "Qt6 WebSockets not found: skipping chess_net (online play)")
    return()
endif()

qt_standard_project_setup()

qt_add_library(chess_net STATIC
    mqtt_transport.cpp "${PROJECT_SOURCE_DIR}/include/net/mqtt_transport.hpp")
target_include_directories(chess_net PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(chess_net PUBLIC Qt6::Core Qt6::WebSockets chess_warnings PRIVATE mqttc)
if(WIN32)
    # mqtt.h brings in <windows.h>.
    target_compile_definitions(chess_net PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(CHESS_WEB)
    # Publish and subscribe in a real browser: two transports round-trip a
    # message, one drops and reconnects, then another round trip. Prints
    # "net_wasm_check: PASS" (or FAIL) to the console. Not part of the site.
    qt_add_executable(net_wasm_check "${PROJECT_SOURCE_DIR}/tests/net/net_wasm_check.cpp")
    target_link_libraries(net_wasm_check PRIVATE chess_net)
endif()
