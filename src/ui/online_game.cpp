/**
 * @file online_game.cpp
 * @brief OnlineGame: the session, its MQTT transport and the friend as the
 *        controller's opponent engine.
 */

#include "ui/online_game.hpp"

#include <QByteArrayView>
#include <QDateTime>
#include <QMessageAuthenticationCode>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <span>
#include <format>
#include <utility>

#include "core/notation.hpp"
#include "online/protocol.hpp"

using namespace chess;
using namespace chess::online;

// ---------------------------------------------------------------------------
// RemotePlayer
// ---------------------------------------------------------------------------

void RemotePlayer::search_async(SearchRequest, SearchCallback done) {
    if (pending_) std::exchange(pending_, {})(std::unexpected(std::string("cancelled")));
    pending_ = std::move(done);
    if (on_request) on_request();
}

void RemotePlayer::cancel_pending() {
    if (pending_) std::exchange(pending_, {})(std::unexpected(std::string("cancelled")));
}

bool RemotePlayer::deliver(const std::string& uci) {
    if (!pending_) return false;
    std::exchange(pending_, {})(SearchResult{.bestmove = uci, .lines = {}});
    return true;
}

// ---------------------------------------------------------------------------
// OnlineGame
// ---------------------------------------------------------------------------

namespace {

std::string hmacSha256(std::string_view key, std::string_view data) {
    const QByteArray tag = QMessageAuthenticationCode::hash(QByteArrayView(data.data(), qsizetype(data.size())),
                                                            QByteArrayView(key.data(), qsizetype(key.size())),
                                                            QCryptographicHash::Sha256);
    return tag.toStdString();
}

const char* outcomeText(Outcome o) {
    switch (o) {
        case Outcome::WhiteWins: return "1-0";
        case Outcome::BlackWins: return "0-1";
        case Outcome::Draw: return "1/2-1/2";
        case Outcome::Ongoing: break;
    }
    return "*";
}

std::string uciList(std::span<const Move> moves) {
    std::string out;
    for (const std::string& m : to_uci(moves)) out += std::format("{}\"{}\"", out.empty() ? "" : ",", m);
    return "[" + out + "]";
}

}  // namespace

OnlineGame::OnlineGame(Role role, Invite invite, const QUrl& broker, GameController& game, QObject* parent)
    : QObject(parent),
      role_(role),
      invite_(std::move(invite)),
      game_(game),
      transport_(std::make_unique<net::MqttTransport>(broker)),
      session_(std::make_unique<Session>(role, invite_, *transport_, hmacSha256, steady_)) {
    session_->add_listener(this);
    // Asked from inside the controller's own call: catch up on the next turn
    // of the event loop, never re-entering it.
    remote_.on_request = [this] { QTimer::singleShot(0, this, [this] { sync(); }); };
}

OnlineGame::~OnlineGame() {
    remote_.cancel_pending();
    session_->remove_listener(this);
}

void OnlineGame::start(const GameSetup& setup) {
    if (role_ == Role::Host) session_->host(setup);
    session_->start();
    if (role_ == Role::Host) {
        started_on_board_ = true;
        emit ready(setup.host_color);
    }
}

bool OnlineGame::resume(const HostSave& save) {
    if (role_ != Role::Host || !session_->restore(save, QDateTime::currentMSecsSinceEpoch())) return false;
    session_->start();
    started_on_board_ = true;
    emit ready(session_->my_color());  // a new game on the board...
    rebuild();                         // ...then the saved one in its place
    return true;
}

std::string OnlineGame::saveText() const { return encode_save(session_->save(QDateTime::currentMSecsSinceEpoch())); }

void OnlineGame::setup_received() {
    if (started_on_board_) return;
    started_on_board_ = true;
    emit ready(session_->my_color());  // the window starts the game on the board
    sync();                            // then catch up with the moves already played
}

void OnlineGame::moves_changed() {
    sync();
    emit changed();
}

void OnlineGame::result_changed() {
    if (started_on_board_) game_.end_game(session_->result());
    emit changed();
}

void OnlineGame::localMoved() {
    const auto& shown = game_.game().moves();
    const auto& real = session_->game().moves();
    if (shown.size() == real.size()) return;  // nothing new from the player
    if (shown.size() != real.size() + 1 || !session_->play(shown.back())) rebuild();
}

void OnlineGame::resign() { session_->resign(); }

void OnlineGame::sync() {
    if (!started_on_board_) return;
    const auto& shown = game_.game().moves();
    const auto& real = session_->game().moves();
    const bool prefix = shown.size() <= real.size() && std::equal(shown.begin(), shown.end(), real.begin());
    if (!prefix) return rebuild();
    if (shown.size() == real.size()) return;
    // One move ahead, the friend's, and the controller waits for it: play it as the engine's.
    if (real.size() == shown.size() + 1 && remote_.waiting()) {
        if (remote_.deliver(to_uci(real.back()))) ++delivered_;
        return;
    }
    // The controller isn't asking yet (it will, and on_request brings us back),
    // unless the session is further ahead than one move: then start over from it.
    if (real.size() > shown.size() + 1) rebuild();
}

void OnlineGame::rebuild() {
    remote_.cancel_pending();
    game_.resume_game(session_->game(), session_->my_color());
    game_.end_game(session_->result());
}

std::string OnlineGame::stateJson() const {
    const Session& s = *session_;
    const ClockState c = s.clocks();
    const GameEnd r = s.result();
    const SessionStats& st = s.stats();
    const TimeSync ts = s.time_sync();
    const char* connection = s.connection() == Connection::Connected ? "connected"
                             : s.connection() == Connection::Reconnecting ? "reconnecting"
                                                                          : "connecting";
    return std::format(
        "{{\"role\":\"{}\",\"connection\":\"{}\",\"setup\":{},\"me\":\"{}\",\"fen\":\"{}\",\"board_fen\":\"{}\","
        "\"moves\":{},\"board_moves\":{},\"delivered\":{},\"white_ms\":{},\"black_ms\":{},\"running\":{},"
        "\"active\":\"{}\",\"result\":\"{}\",\"bad_tag\":{},\"rejected\":{},\"duplicates\":{},\"gaps\":{},"
        "\"now_ms\":{},\"samples\":{},\"offset_ms\":{},\"delay_ms\":{},\"shift_ms\":{},\"peer_silent\":{}}}",
        role_ == Role::Host ? "host" : "guest", connection, s.setup() ? "true" : "false",
        s.my_color() == Color::White ? "w" : "b", s.game().position().fen(), game_.game().position().fen(),
        uciList(s.game().moves()), uciList(game_.game().moves()), delivered_, c.white.count(), c.black.count(),
        c.running ? "true" : "false", c.active == Color::White ? "w" : "b", outcomeText(r.outcome), st.bad_tag,
        st.rejected_move, st.duplicates, st.gaps,
        std::chrono::duration_cast<std::chrono::milliseconds>(steady_.now().time_since_epoch()).count(), ts.samples,
        ts.offset.count(), ts.delay.count(), ts.shift.count(), s.peer_silent() ? "true" : "false");
}
