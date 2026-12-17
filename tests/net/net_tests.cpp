/**
 * @file net_tests.cpp
 * @brief MqttTransport against the real public broker: publish and
 *        subscribe, our own messages coming back, and the reconnect after a
 *        dropped connection. Skipped when the broker can't be reached.
 */

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "net/mqtt_transport.hpp"

using chess::net::MqttTransport;

namespace {

// The transports need an event loop; gtest_main owns main(), so the
// application object lives in a test environment.
class QtEnvironment : public ::testing::Environment {
public:
    void SetUp() override { app_ = new QCoreApplication(argc_, argv_); }
    void TearDown() override { delete app_; }

private:
    int argc_ = 1;
    char name_[10] = "net_tests";
    char* argv_[2] = {name_, nullptr};
    QCoreApplication* app_ = nullptr;
};
[[maybe_unused]] const auto* const kEnvironment = ::testing::AddGlobalTestEnvironment(new QtEnvironment);

// Processes events until `done` or the timeout.
bool waitFor(const std::function<bool()>& done, int ms) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

std::string randomTopic() {
    return "chess/v1/test-" +
           QString::number(QRandomGenerator::system()->generate64(), 16).toStdString();
}

// A transport and what it reported.
struct Peer {
    explicit Peer(QUrl broker = QUrl(QString::fromLatin1(MqttTransport::kDefaultBroker)))
        : transport(std::move(broker)) {}

    MqttTransport transport;
    std::vector<std::string> got;
    int connects = 0;
    int disconnects = 0;

    void start(const std::string& topic) {
        transport.start(topic, {.connected = [this] { ++connects; },
                                .disconnected = [this] { ++disconnects; },
                                .received = [this](std::string_view p) { got.emplace_back(p); }});
    }
    bool has(const std::string& payload) const {
        return std::find(got.begin(), got.end(), payload) != got.end();
    }
};

constexpr int kBrokerWaitMs = 10'000;

#define CONNECT_OR_SKIP(a, b)                                                                      \
    do {                                                                                           \
        if (!waitFor([&] { return (a).transport.connected() && (b).transport.connected(); },      \
                     kBrokerWaitMs))                                                               \
            GTEST_SKIP() << "the broker " << MqttTransport::kDefaultBroker                         \
                         << " can't be reached (no internet?)";                                    \
    } while (false)

}  // namespace

TEST(MqttTransport, PublishReachesTheOtherSideAndComesBack) {
    const auto topic = randomTopic();
    Peer a, b;
    a.start(topic);
    b.start(topic);
    CONNECT_OR_SKIP(a, b);
    EXPECT_EQ(a.connects, 1);
    EXPECT_EQ(b.connects, 1);

    const std::string binary("move\0with a zero byte", 21);
    a.transport.publish("hello");
    a.transport.publish(binary);
    ASSERT_TRUE(waitFor([&] { return b.got.size() >= 2 && a.got.size() >= 2; }, kBrokerWaitMs));
    EXPECT_EQ(b.got, (std::vector<std::string>{"hello", binary}));  // in order
    EXPECT_EQ(a.got, (std::vector<std::string>{"hello", binary}));  // our own, back
    EXPECT_EQ(a.disconnects + b.disconnects, 0);
}

TEST(MqttTransport, ReconnectsAndResubscribesAfterADrop) {
    const auto topic = randomTopic();
    Peer a, b;
    a.start(topic);
    b.start(topic);
    CONNECT_OR_SKIP(a, b);

    b.transport.dropConnectionForTest();
    EXPECT_FALSE(b.transport.connected());
    EXPECT_EQ(b.disconnects, 1);
    b.transport.publish("lost");  // dropped while disconnected, no harm done

    // Sent while b is away: MQTT doesn't keep it for a clean session, so b
    // never sees it (the session layer's replay covers this).
    a.transport.publish("while away");
    ASSERT_TRUE(waitFor([&] { return a.has("while away"); }, kBrokerWaitMs));

    ASSERT_TRUE(waitFor([&] { return b.transport.connected(); }, 15'000)) << "no reconnect";
    EXPECT_EQ(b.connects, 2);
    EXPECT_EQ(b.transport.connectCount(), 2);

    a.transport.publish("after");
    ASSERT_TRUE(waitFor([&] { return b.has("after"); }, kBrokerWaitMs));
    EXPECT_FALSE(b.has("while away"));
    EXPECT_FALSE(a.has("lost"));
    EXPECT_EQ(a.disconnects, 0);
}

TEST(MqttTransport, UnreachableBrokerNeverReportsConnected) {
    // Nothing listens on port 9 of this machine: the attempt fails at once
    // and the transport keeps retrying quietly.
    Peer p(QUrl(QStringLiteral("ws://127.0.0.1:9/mqtt")));
    p.start(randomTopic());
    waitFor([] { return false; }, 1500);
    EXPECT_FALSE(p.transport.connected());
    p.transport.publish("nowhere");
    EXPECT_EQ(p.connects, 0);
    EXPECT_EQ(p.disconnects, 0);
    EXPECT_TRUE(p.got.empty());
}
