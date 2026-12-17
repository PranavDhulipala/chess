/**
 * @file mqtt_transport.hpp
 * @brief An online game's Transport: MQTT 3.1.1 (MQTT-C) over a secure
 *        WebSocket (QWebSocket), on the desktop and in the browser.
 */

#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "online/transport.hpp"

class QWebSocket;
struct mqtt_client;

namespace chess::net {

/**
 * @brief Connects to an MQTT broker over WebSocket, subscribes to one topic
 *        at QoS 1 and keeps reconnecting after a drop.
 *
 * MQTT-C does the protocol (CONNECT, SUBSCRIBE, PUBLISH with acks,
 * keep-alive); this class carries its bytes over a QWebSocket (subprotocol
 * `mqtt`) and drives it from the socket's messages and a short timer. After
 * a drop it reconnects with backoff (1, 2, 4, 8, then every 10 seconds),
 * with a fresh client id, a clean session and a new subscription.
 *
 * Lives on one thread (the one that created it); never blocks, so it works
 * in the browser build, which can't run nested event loops.
 */
class MqttTransport final : public QObject, public chess::online::Transport {
    Q_OBJECT
public:
    /** @brief EMQX's free public broker (anyone can read its messages). */
    static constexpr const char* kDefaultBroker = "wss://broker.emqx.io:8084/mqtt";

    /**
     * @brief Creates an idle transport; start() connects.
     * @param broker The broker's WebSocket URL, path included (EMQX: `/mqtt`).
     * @param parent The QObject parent.
     */
    explicit MqttTransport(QUrl broker = QUrl(QString::fromLatin1(kDefaultBroker)),
                           QObject* parent = nullptr);
    ~MqttTransport() override;

    MqttTransport(const MqttTransport&) = delete;
    MqttTransport& operator=(const MqttTransport&) = delete;

    void start(std::string topic, Handlers handlers) override;
    void publish(std::string_view payload) override;
    bool connected() const override;

    /**
     * @brief Test only: aborts the WebSocket as a network drop would (no MQTT
     *        DISCONNECT), so the disconnected handler and the reconnect run.
     * @note Not reachable from the app's UI; the end-to-end tests call it.
     */
    void dropConnectionForTest();

    /** @brief How many times the connection has been (re)established. */
    int connectCount() const { return connects_; }

    /** @brief Internal: MQTT-C's socket functions and callback, defined in the .cpp. */
    struct Io;

private:

    void connectSocket();
    void onSocketOpen();
    void sync();
    void connectionLost();
    void teardown();
    void scheduleReconnect();
    void deliver();

    QUrl broker_;
    std::string topic_;
    Handlers handlers_;

    QPointer<QWebSocket> socket_;
    std::unique_ptr<mqtt_client> client_;
    std::vector<unsigned char> sendBuffer_;
    std::vector<unsigned char> recvBuffer_;
    std::string clientId_;

    std::string inbound_;                // socket bytes MQTT-C hasn't read yet
    std::vector<std::string> received_;  // payloads to hand out after mqtt_sync
    bool inSync_ = false;
    bool ready_ = false;                 // connected and subscribed
    int connects_ = 0;
    int backoffMs_ = 1000;
    QElapsedTimer clock_;
    qint64 lastReceiveMs_ = 0;           // for detecting a silently dead connection
    qint64 attemptStartMs_ = 0;

    QTimer tick_;       // keep-alive, retries, timeouts
    QTimer reconnect_;  // single shot: the next attempt
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace chess::net
