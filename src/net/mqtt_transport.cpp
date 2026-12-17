/**
 * @file mqtt_transport.cpp
 * @brief MqttTransport: MQTT-C's socket functions over a QWebSocket, the
 *        connection's life cycle and the reconnect with backoff.
 */

#include "net/mqtt_transport.hpp"

#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QWebSocket>
#include <QWebSocketHandshakeOptions>
#include <QtDebug>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <utility>

#include <mqtt.h>

namespace chess::net {

namespace {

constexpr std::uint16_t kKeepAliveSeconds = 20;
// Nothing received for this long while connected (MQTT-C pings after
// kKeepAliveSeconds of silence, and the broker answers): the connection is
// dead even if the socket hasn't noticed, as after a phone loses its network.
constexpr qint64 kSilenceLimitMs = 30'000;
constexpr qint64 kConnectLimitMs = 10'000;  // socket open plus CONNACK and SUBACK
constexpr int kFirstBackoffMs = 1'000;
constexpr int kMaxBackoffMs = 10'000;
constexpr std::size_t kBufferBytes = 64 * 1024;  // the largest message plus unacked ones

std::string randomClientId() {
    // 22 characters: within MQTT 3.1.1's guaranteed 23.
    return "chess-" + QString::number(QRandomGenerator::system()->generate64(), 16)
                          .rightJustified(16, u'0').toStdString();
}

}  // namespace

// MQTT-C calls these through mqtt_pal_sendall/mqtt_pal_recvall, with the
// handle we gave mqtt_init: the transport.
struct MqttTransport::Io {
    static ssize_t send(MqttTransport& t, const void* buf, std::size_t len) {
        if (!t.socket_ || t.socket_->state() != QAbstractSocket::ConnectedState)
            return MQTT_ERROR_SOCKET_ERROR;
        // One MQTT packet per WebSocket frame; the socket queues what the
        // network can't take yet, so everything counts as sent.
        const qint64 sent = t.socket_->sendBinaryMessage(
            QByteArray(static_cast<const char*>(buf), static_cast<qsizetype>(len)));
        if (sent < 0) return MQTT_ERROR_SOCKET_ERROR;
        return static_cast<ssize_t>(len);
    }

    static ssize_t receive(MqttTransport& t, void* buf, std::size_t size) {
        // Non-blocking: hands over what the socket has delivered; 0 means "try later".
        const std::size_t n = std::min(size, t.inbound_.size());
        std::memcpy(buf, t.inbound_.data(), n);
        t.inbound_.erase(0, n);
        return static_cast<ssize_t>(n);
    }

    static void onPublish(void** state, mqtt_response_publish* publish) {
        auto& t = *static_cast<MqttTransport*>(*state);
        const std::string_view topic(static_cast<const char*>(publish->topic_name),
                                     publish->topic_name_size);
        if (topic != t.topic_) return;
        // Handed out after mqtt_sync returns: MQTT-C holds its mutex during
        // this callback, and a handler that publishes would deadlock on it.
        t.received_.emplace_back(static_cast<const char*>(publish->application_message),
                                 publish->application_message_size);
    }
};

MqttTransport::MqttTransport(QUrl broker, QObject* parent)
    : QObject(parent), broker_(std::move(broker)) {
    tick_.setInterval(100);
    connect(&tick_, &QTimer::timeout, this, [this] {
        const qint64 now = clock_.elapsed();
        if (!ready_ && now - attemptStartMs_ > kConnectLimitMs) {
            qWarning("MqttTransport: no connection to %s after %lld ms",
                     qPrintable(broker_.toString()), static_cast<long long>(kConnectLimitMs));
            connectionLost();
            return;
        }
        if (ready_ && now - lastReceiveMs_ > kSilenceLimitMs) {
            qWarning("MqttTransport: nothing from the broker for %lld ms, reconnecting",
                     static_cast<long long>(kSilenceLimitMs));
            connectionLost();
            return;
        }
        sync();
    });
    reconnect_.setSingleShot(true);
    connect(&reconnect_, &QTimer::timeout, this, &MqttTransport::connectSocket);
    clock_.start();
}

MqttTransport::~MqttTransport() { teardown(); }

void MqttTransport::start(std::string topic, Handlers handlers) {
    teardown();
    topic_ = std::move(topic);
    handlers_ = std::move(handlers);
    backoffMs_ = kFirstBackoffMs;
    connectSocket();
}

bool MqttTransport::connected() const { return ready_; }

void MqttTransport::publish(std::string_view payload) {
    if (!ready_) return;  // the session resends after reconnecting
    const auto err = mqtt_publish(client_.get(), topic_.c_str(), payload.data(), payload.size(),
                                  MQTT_PUBLISH_QOS_1);
    if (err != MQTT_OK) {
        qWarning("MqttTransport: publish failed: %s", mqtt_error_str(err));
        connectionLost();
        return;
    }
    // Sent on the next turn of the event loop, not now: a publish from
    // inside a handler mustn't run mqtt_sync (and more handlers) under it.
    QTimer::singleShot(0, this, &MqttTransport::sync);
}

void MqttTransport::dropConnectionForTest() {
    if (socket_) connectionLost();
}

void MqttTransport::connectSocket() {
    teardown();
    auto* socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    socket_ = socket;
    connect(socket, &QWebSocket::connected, this, &MqttTransport::onSocketOpen);
    connect(socket, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray& data) {
        inbound_.append(data.constData(), static_cast<std::size_t>(data.size()));
        lastReceiveMs_ = clock_.elapsed();
        sync();
    });
    // Queued: a socket can report its end from inside sendBinaryMessage,
    // that is inside mqtt_sync, where the client mustn't be destroyed.
    const auto lost = [this, socket] {
        if (socket == socket_) connectionLost();
    };
    connect(socket, &QWebSocket::disconnected, this, lost, Qt::QueuedConnection);
    connect(socket, &QWebSocket::errorOccurred, this, lost, Qt::QueuedConnection);

    QWebSocketHandshakeOptions options;
    options.setSubprotocols({QStringLiteral("mqtt")});
    attemptStartMs_ = clock_.elapsed();
    tick_.start();
    socket->open(QNetworkRequest(broker_), options);
}

void MqttTransport::onSocketOpen() {
    client_ = std::make_unique<mqtt_client>();
    sendBuffer_.assign(kBufferBytes, 0);
    recvBuffer_.assign(kBufferBytes, 0);
    clientId_ = randomClientId();
    lastReceiveMs_ = clock_.elapsed();

    mqtt_init(client_.get(), this, sendBuffer_.data(), sendBuffer_.size(), recvBuffer_.data(),
              recvBuffer_.size(), &Io::onPublish);
    client_->publish_response_callback_state = this;
    // A clean session each time: nothing is queued for us on the broker,
    // the session layer replays what we missed.
    auto err = mqtt_connect(client_.get(), clientId_.c_str(), nullptr, nullptr, 0, nullptr,
                            nullptr, MQTT_CONNECT_CLEAN_SESSION, kKeepAliveSeconds);
    if (err == MQTT_OK) err = mqtt_subscribe(client_.get(), topic_.c_str(), 1);
    if (err != MQTT_OK) {
        qWarning("MqttTransport: connect failed: %s", mqtt_error_str(err));
        connectionLost();
        return;
    }
    sync();
}

void MqttTransport::sync() {
    if (!client_ || inSync_) return;
    inSync_ = true;
    const auto err = mqtt_sync(client_.get());
    inSync_ = false;
    if (err != MQTT_OK) {
        qWarning("MqttTransport: %s", mqtt_error_str(err));
        connectionLost();
        return;
    }
    if (!ready_ && !mqtt_mq_find(&client_->mq, MQTT_CONTROL_CONNECT, nullptr) &&
        !mqtt_mq_find(&client_->mq, MQTT_CONTROL_SUBSCRIBE, nullptr)) {
        // CONNACK and SUBACK are in (MQTT-C turns a refusal into an error above).
        ready_ = true;
        ++connects_;
        backoffMs_ = kFirstBackoffMs;
        const std::weak_ptr<bool> alive = alive_;
        if (handlers_.connected) handlers_.connected();
        if (alive.expired()) return;
    }
    deliver();
}

void MqttTransport::deliver() {
    if (received_.empty()) return;
    const auto batch = std::exchange(received_, {});
    const std::weak_ptr<bool> alive = alive_;
    for (const auto& payload : batch) {
        if (handlers_.received) handlers_.received(payload);
        if (alive.expired()) return;  // a handler destroyed us
    }
}

void MqttTransport::connectionLost() {
    const bool wasReady = ready_;
    teardown();
    scheduleReconnect();
    if (wasReady && handlers_.disconnected) handlers_.disconnected();
}

void MqttTransport::teardown() {
    ready_ = false;
    tick_.stop();
    reconnect_.stop();
    client_.reset();
    inbound_.clear();
    received_.clear();
    if (socket_) {
        QWebSocket* socket = socket_;
        socket_ = nullptr;
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}

void MqttTransport::scheduleReconnect() {
    reconnect_.start(backoffMs_);
    backoffMs_ = std::min(backoffMs_ * 2, kMaxBackoffMs);
}

}  // namespace chess::net

// MQTT-C's platform functions (MQTT_USE_CUSTOM_SOCKET_HANDLE): declared in
// mqtt_pal.h with C linkage, called from inside mqtt_sync on the owner's thread.

ssize_t mqtt_pal_sendall(mqtt_pal_socket_handle fd, const void* buf, size_t len, int /*flags*/) {
    return chess::net::MqttTransport::Io::send(*static_cast<chess::net::MqttTransport*>(fd), buf,
                                               len);
}

ssize_t mqtt_pal_recvall(mqtt_pal_socket_handle fd, void* buf, size_t bufsz, int /*flags*/) {
    return chess::net::MqttTransport::Io::receive(*static_cast<chess::net::MqttTransport*>(fd),
                                                  buf, bufsz);
}
