/**
 * @file online_game.hpp
 * @brief An online game against a friend, wired into the GameController: the
 *        friend stands where the engine usually does.
 *
 * The session (online/session.hpp) keeps the authoritative game; the
 * GameController keeps showing it. The friend's moves reach the controller
 * as an IEngine's answers (RemotePlayer), the player's moves go from the
 * controller to the session, and whenever the two disagree the controller is
 * rebuilt from the session.
 */

#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

#include <cstddef>
#include <memory>
#include <string>

#include "app/game_controller.hpp"
#include "engine/engine.hpp"
#include "net/mqtt_transport.hpp"
#include "online/session.hpp"

/**
 * @brief The friend, as the GameController's opponent engine: a search
 *        request is answered when the friend's move arrives.
 */
class RemotePlayer final : public chess::IEngine {
public:
    /** @brief Holds the request until deliver(); `on_request` runs right after. */
    void search_async(chess::SearchRequest request, chess::SearchCallback done) override;
    /** @brief Fails the waiting request with "cancelled". */
    void cancel_pending() override;
    /**
     * @brief Answers the waiting request.
     * @param uci The friend's move.
     * @return False if nothing was waiting.
     */
    bool deliver(const std::string& uci);
    /** @brief Whether the controller is waiting for the friend's move. */
    bool waiting() const { return static_cast<bool>(pending_); }

    std::function<void()> on_request;  // the controller asked: maybe the move is already here

private:
    chess::SearchCallback pending_;
};

/** @brief One online game, for the main window. Lives as long as the game. */
class OnlineGame final : public QObject, private chess::online::SessionListener {
    Q_OBJECT
public:
    /**
     * @brief Creates the session and its transport; nothing is sent until start().
     * @param role Host or guest.
     * @param invite The room and its secret.
     * @param broker The MQTT broker's WebSocket URL.
     * @param game The controller that shows the game.
     * @param parent The QObject parent.
     */
    OnlineGame(chess::online::Role role, chess::online::Invite invite, const QUrl& broker, chess::GameController& game,
               QObject* parent = nullptr);
    ~OnlineGame() override;

    /** @brief Host: offers `setup` and connects. Guest: connects; ready() follows the host's first message. */
    void start(const chess::online::GameSetup& setup = {});
    /**
     * @brief Host: picks up a saved game (see Session::restore), connects and shows it.
     * @param save From saveText() in an earlier run.
     * @return False if the save doesn't fit this room or its moves don't replay.
     */
    bool resume(const chess::online::HostSave& save);
    /** @brief Host: the save to keep, as text (it holds the invite's secret). */
    std::string saveText() const;
    /** @brief The player's move reached the controller: send it (or rebuild if the session refuses). */
    void localMoved();
    /** @brief The player resigns. */
    void resign();

    /** @brief The opponent engine to put behind the controller's SwitchableEngine. */
    chess::IEngine& opponent() { return remote_; }
    /** @brief The session. */
    const chess::online::Session& session() const { return *session_; }
    /** @brief Host: ends the game on time if a flag fell; call it from the clock timer. */
    void tick() { session_->tick(); }
    /** @brief The invite. */
    const chess::online::Invite& invite() const { return invite_; }
    /** @brief Host or guest. */
    chess::online::Role role() const { return role_; }
    /** @brief How many of the friend's moves reached the board (each once, or the boards disagree). */
    int delivered() const { return delivered_; }
    /** @brief Test only: drops the WebSocket as a network failure would. */
    void dropConnectionForTest() { transport_->dropConnectionForTest(); }
    /** @brief The state as one JSON line, for the end-to-end test hooks. */
    std::string stateJson() const;

signals:
    /** @brief The game is known (the host at once, the guest after the host's first message): show it. */
    void ready(chess::Color me);
    /** @brief Clocks, connection or result changed: repaint. */
    void changed();

private:
    void setup_received() override;
    void moves_changed() override;
    void clocks_changed() override { emit changed(); }
    void result_changed() override;
    void connection_changed() override { emit changed(); }
    void sync();     // bring the controller in step with the session
    void rebuild();  // the controller disagrees: replace its game with the session's

    chess::online::Role role_;
    chess::online::Invite invite_;
    chess::GameController& game_;
    chess::SteadyClock steady_;
    std::unique_ptr<chess::net::MqttTransport> transport_;
    std::unique_ptr<chess::online::Session> session_;
    RemotePlayer remote_;
    bool started_on_board_ = false;  // ready() was emitted
    int delivered_ = 0;
};
