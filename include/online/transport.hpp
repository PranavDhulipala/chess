/**
 * @file transport.hpp
 * @brief How an online game's messages travel: publish to the room, receive
 *        from it. The session doesn't know it is MQTT.
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace chess::online {

/**
 * @brief A connection to one room's message stream (an MQTT topic).
 *
 * Every call, and every handler, happens on the owner's thread. A transport
 * keeps reconnecting by itself after a drop; the session recovers what was
 * missed (see session.hpp).
 */
class Transport {
public:
    /** @brief What the transport reports. Any of them may be empty. */
    struct Handlers {
        // Connected and subscribed to the room: published messages now arrive.
        std::function<void()> connected;
        // The connection dropped; the transport is reconnecting.
        std::function<void()> disconnected;
        // A message on the room's topic. Our own messages come back too.
        std::function<void(std::string_view payload)> received;
    };

    virtual ~Transport() = default;

    /**
     * @brief Connects and subscribes to a topic, and keeps reconnecting until destroyed.
     * @param topic The room's topic.
     * @param handlers Called on the owner's thread.
     */
    virtual void start(std::string topic, Handlers handlers) = 0;
    /**
     * @brief Publishes a message to the topic (at least once while connected).
     * @param payload The message.
     * @note Dropped while disconnected: the session resends after reconnecting.
     */
    virtual void publish(std::string_view payload) = 0;
    /** @brief Whether the transport is connected and subscribed. */
    virtual bool connected() const = 0;
};

}  // namespace chess::online
