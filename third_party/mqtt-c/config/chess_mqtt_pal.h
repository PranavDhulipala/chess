/**
 * @file chess_mqtt_pal.h
 * @brief MQTT-C's platform header with our socket handle: an opaque pointer
 *        to the Qt WebSocket transport that owns the client.
 *
 * Included by mqtt.h through MQTTC_PAL_FILE. MQTT_USE_CUSTOM_SOCKET_HANDLE
 * makes upstream's mqtt_pal.h leave the handle type to us, so it must be
 * declared before that header.
 */

#ifndef CHESS_MQTT_PAL_H
#define CHESS_MQTT_PAL_H

/** @brief The transport behind a client (chess::net::MqttTransport). */
typedef void* mqtt_pal_socket_handle;

#include <mqtt_pal.h>

#endif
