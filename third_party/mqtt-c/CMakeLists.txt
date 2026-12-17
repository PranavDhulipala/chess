# MQTT-C v1.1.7 (https://github.com/LiamBindle/MQTT-C, MIT, see LICENSE):
# include/ and src/mqtt.c are the upstream files, unmodified (tag v1.1.7,
# commit 102e59c). Upstream's src/mqtt_pal.c is left out: with
# MQTT_USE_CUSTOM_SOCKET_HANDLE it compiles to nothing, and we supply
# mqtt_pal_sendall/mqtt_pal_recvall ourselves (src/net/mqtt_transport.cpp).
#
# The custom handle's type comes from config/chess_mqtt_pal.h, which
# upstream's MQTTC_PAL_FILE hook includes in place of mqtt_pal.h.

add_library(mqttc STATIC src/mqtt.c)
target_include_directories(mqttc SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/config")
target_compile_definitions(mqttc PUBLIC
    MQTT_USE_CUSTOM_SOCKET_HANDLE MQTTC_PAL_FILE=chess_mqtt_pal.h)
# Third-party code: not held to our warning flags, and its own warnings
# (e.g. casting -1 to the handle type) are not ours to fix.
if(MSVC)
    target_compile_options(mqttc PRIVATE /w)
else()
    target_compile_options(mqttc PRIVATE -w)
endif()
if(WIN32)
    target_link_libraries(mqttc PUBLIC ws2_32)  # htons/ntohs
else()
    find_package(Threads REQUIRED)  # its mutexes are pthread mutexes
    target_link_libraries(mqttc PUBLIC Threads::Threads)
endif()
