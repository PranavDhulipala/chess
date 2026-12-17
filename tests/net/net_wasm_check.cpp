/**
 * @file net_wasm_check.cpp
 * @brief MqttTransport in a real browser (the WebAssembly build): two
 *        transports round-trip a message through the public broker, one
 *        drops and reconnects, then another round trip. Prints
 *        "net_wasm_check: PASS" or "net_wasm_check: FAIL ..." to the console.
 *
 * The browser can't wait in a loop, so the check is a list of steps driven
 * by a timer: each step waits for its condition, then acts.
 */

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "net/mqtt_transport.hpp"

using chess::net::MqttTransport;

namespace {

void say(const std::string& line) {
    std::printf("net_wasm_check: %s\n", line.c_str());
    std::fflush(stdout);
}

struct Peer {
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

struct Step {
    std::string name;
    std::function<bool()> ready;  // waited for, up to `limitMs`
    std::function<bool()> act;    // then run; false fails the check
    qint64 limitMs = 15'000;
};

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const std::string topic =
        "chess/v1/test-" + QString::number(QRandomGenerator::system()->generate64(), 16).toStdString();
    say("broker " + std::string(MqttTransport::kDefaultBroker) + ", topic " + topic);

    auto* a = new Peer;
    auto* b = new Peer;
    const auto always = [] { return true; };
    std::vector<Step> steps = {
        {"start", always, [=] { a->start(topic); b->start(topic); return true; }},
        {"both connected", [=] { return a->transport.connected() && b->transport.connected(); },
         [=] { a->transport.publish("hello"); return true; }},
        {"hello received by both", [=] { return a->has("hello") && b->has("hello"); },
         [=] {
             b->transport.dropConnectionForTest();
             if (b->transport.connected() || b->disconnects != 1) return false;
             a->transport.publish("while away");
             return true;
         }},
        {"b reconnected", [=] { return b->transport.connected(); },
         [=] {
             a->transport.publish("after");
             return b->connects == 2 && b->transport.connectCount() == 2;
         }},
        {"after received by b", [=] { return b->has("after"); },
         [=] { return !b->has("while away") && a->disconnects == 0; }},
    };

    std::size_t next = 0;
    QElapsedTimer stepClock;
    stepClock.start();
    auto* timer = new QTimer(&app);
    QObject::connect(timer, &QTimer::timeout, [&, timer] {
        const Step& step = steps[next];
        if (!step.ready()) {
            if (stepClock.elapsed() > step.limitMs) {
                say("FAIL: timed out waiting for: " + step.name);
                timer->stop();
            }
            return;
        }
        if (!step.act()) {
            say("FAIL: wrong state after: " + step.name);
            timer->stop();
            return;
        }
        say("ok " + step.name + " (" + std::to_string(stepClock.elapsed()) + " ms)");
        stepClock.restart();
        if (++next == steps.size()) {
            say("PASS");
            timer->stop();
        }
    });
    timer->start(50);
    return app.exec();
}
