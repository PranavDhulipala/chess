/**
 * @file session.cpp
 * @brief The online game's state machine: the host keeps the game and the
 *        clocks, the guest proposes and mirrors.
 *
 * The host's clock starts when the guest first says hello (both players are
 * in the room), or at the first move if the host moves before that.
 *
 * In a timed game the guest probes the host's clock (NTP's four timestamps)
 * and keeps the estimate from the round trip that took least time: the true
 * offset is within half of it. The probes double as the guest's heartbeat
 * (untimed games send them too), so each side notices when the other has
 * gone quiet. Each host state says when the host read its
 * clocks, so the guest runs the active clock from that moment rather than
 * from the state's arrival. Only the display uses it: the host times a move
 * when it receives it.
 */
#include "online/session.hpp"

#include <algorithm>
#include <deque>
#include <vector>

#include "core/notation.hpp"
#include "online/protocol.hpp"

namespace chess::online {

namespace {

constexpr Millis kHelloRetry{2000};  // how often a guest without the setup says hello again
// A restarted host numbers its messages this far above the saved number: it
// may have sent some after the last save, and the guest ignores host
// messages numbered at or below one it has seen.
constexpr std::uint64_t kSeqGapAfterRestart = 1'000'000;

// Time probes: a burst after connecting (timed games), then a steady
// trickle that is also the guest's heartbeat.
constexpr int kBurstProbes = 5;
constexpr Millis kBurstInterval{1000};
constexpr Millis kProbeInterval{5000};
// Three heartbeats missed: more than a slow network, so the other app is gone.
constexpr Millis kSilentAfter{15'000};
constexpr std::size_t kSamplesKept = 8;    // the estimate is the best of these
constexpr std::size_t kProbesOutstanding = 8;
constexpr Millis kMaxShift{2000};          // never move a state's clocks back further than this

std::int64_t ms(ClockSource::TimePoint t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count();
}

GameEnd board_end(const Game& game) {
    const GameResult r = game.result();
    switch (r.reason) {
        case EndReason::None: return {};
        case EndReason::Checkmate: return {r.outcome, Ending::Checkmate};
        case EndReason::Stalemate: return {r.outcome, Ending::Stalemate};
        case EndReason::FiftyMoveRule: return {r.outcome, Ending::FiftyMoveRule};
        case EndReason::ThreefoldRepetition: return {r.outcome, Ending::ThreefoldRepetition};
        case EndReason::InsufficientMaterial: return {r.outcome, Ending::InsufficientMaterial};
    }
    return {};
}

Outcome win_for(Color c) { return c == Color::White ? Outcome::WhiteWins : Outcome::BlackWins; }
bool over(const GameEnd& e) { return e.outcome != Outcome::Ongoing; }
int count(const Game& g) { return static_cast<int>(g.moves().size()); }

}  // namespace

struct Session::Impl {
    Impl(Role r, Invite i, Transport& t, MacFn m, const ClockSource& c)
        : role(r), invite(std::move(i)), transport(t), mac(std::move(m)), source(c) {}

    Role role;
    Invite invite;
    Transport& transport;
    MacFn mac;
    const ClockSource& source;
    // The transport's handlers hold a weak reference, so a transport that
    // outlives the session never calls into a destroyed one.
    std::shared_ptr<Impl*> self = std::make_shared<Impl*>(this);

    std::optional<GameSetup> setup;
    Game game;
    GameEnd end;
    Connection connection = Connection::Connecting;
    SessionStats stats;
    std::vector<SessionListener*> listeners;
    std::uint64_t seq = 0;  // of our last message
    ClockSource::TimePoint heard_at{};  // the other side's last message, or our connect
    bool silent = false;                // as last told to the listeners

    // Host.
    ChessClock clock;
    bool clock_started = false;
    bool guest_heard = false;  // any message from the guest yet

    // Guest.
    std::optional<Move> pending;             // our move the host hasn't confirmed; the last in `game`
    bool resign_pending = false;             // we resigned and the host hasn't published a result yet
    GameEnd host_end;                        // the host's result, final once set
    ClockState host_clocks;                  // as of `clocks_at`
    ClockSource::TimePoint clocks_at{};
    std::uint64_t last_state_seq = 0;        // older host states are stale
    ClockSource::TimePoint hello_at{};       // our last hello, repeated until the setup arrives
    struct Sample {
        Millis offset;  // host minus guest
        Millis delay;   // round trip, less the host's turnaround
    };
    std::deque<Sample> samples;              // the last kSamplesKept
    int samples_total = 0;
    std::vector<std::int64_t> probes_out;    // t1 of probes not answered yet
    ClockSource::TimePoint probe_at{};
    int burst = 0;                           // probes since connecting or the host's hello
    Millis shift{0};                         // how far back the last state's clocks were moved

    Color me() const {
        const Color host = setup ? setup->host_color : Color::White;
        return role == Role::Host ? host : ~host;
    }
    int confirmed() const { return count(game) - (pending ? 1 : 0); }

    template <class F>
    void notify(F f) {
        for (SessionListener* l : std::vector(listeners)) f(*l);  // a copy: listeners may remove themselves
    }
    void send(Payload p) { transport.publish(encode({role, ++seq, std::move(p)}, invite, mac)); }

    // ---- host ---------------------------------------------------------

    ClockState clocks_now() const {
        if (!clock_started) {
            const Millis base = setup->time_control.base;
            return {base, base, false, game.position().side_to_move()};
        }
        return {std::max(clock.remaining(Color::White), Millis::zero()),
                std::max(clock.remaining(Color::Black), Millis::zero()), clock.running(), clock.active()};
    }

    void publish_state(int from, std::optional<int> rejected = {}) {
        from = std::clamp(from, 0, count(game));
        std::vector<std::string> moves;
        for (const Move& m : game.moves().subspan(static_cast<std::size_t>(from))) moves.push_back(to_uci(m));
        send(HostState{*setup, from, std::move(moves), clocks_now(), end, rejected, ms(source.now())});
    }

    void start_clock(Color to_move) {
        if (clock_started || over(end)) return;
        clock.start(to_move);
        clock_started = true;
        notify([](SessionListener& l) { l.clocks_changed(); });
    }

    void finish(GameEnd e) {
        end = e;
        clock.pause();
        publish_state(count(game));
        notify([](SessionListener& l) { l.clocks_changed(); });
        notify([](SessionListener& l) { l.result_changed(); });
    }

    // Ends the game on time if the side to move's flag fell.
    bool check_flag() {
        if (!clock_started || over(end) || !clock.flagged(clock.active())) return false;
        const Color winner = ~clock.active();
        finish({has_mating_material(game.position(), winner) ? win_for(winner) : Outcome::Draw, Ending::Timeout});
        return true;
    }

    bool host_play(const Move& m) {
        const Color mover = game.position().side_to_move();
        if (!game.play(m)) return false;
        start_clock(mover);  // the press below hands the clock to the other side
        clock.press();
        end = board_end(game);
        if (over(end)) clock.pause();
        publish_state(count(game) - 1);
        notify([](SessionListener& l) { l.moves_changed(); });
        notify([](SessionListener& l) { l.clocks_changed(); });
        if (over(end)) notify([](SessionListener& l) { l.result_changed(); });
        return true;
    }

    void on_guest(const Payload& p, ClockSource::TimePoint received) {
        if (!guest_heard) {
            guest_heard = true;
            notify([](SessionListener& l) { l.connection_changed(); });
        }
        check_flag();
        const int n = count(game);
        if (const auto* h = std::get_if<Hello>(&p)) {
            start_clock(game.position().side_to_move());
            publish_state(std::min(h->moves, n));
        } else if (const auto* mp = std::get_if<MoveProposal>(&p)) {
            on_proposal(*mp, n);
        } else if (std::holds_alternative<ResignRequest>(p)) {
            if (!over(end)) finish({win_for(me()), Ending::Resignation});
            else publish_state(n);  // already over: tell the guest how
        } else if (const auto* probe = std::get_if<TimeProbe>(&p)) {
            send(TimeReply{probe->t1, ms(received), ms(source.now())});
        }
    }

    void on_proposal(const MoveProposal& p, int n) {
        if (p.ply < n) {  // a resend or a replay: confirm again if it is the move we have
            const auto i = static_cast<std::size_t>(p.ply);
            const bool same = parse_uci(game.positions()[i], p.uci) == game.moves()[i];
            ++(same ? stats.duplicates : stats.rejected_move);
            publish_state(p.ply, same ? std::nullopt : std::optional(p.ply));
            return;
        }
        if (p.ply > n) {  // the guest is ahead of the log it mirrors: our log wins
            ++stats.gaps;
            publish_state(n, p.ply);
            return;
        }
        const auto m = parse_uci(game.position(), p.uci);
        if (over(end) || game.position().side_to_move() == me() || !m || !host_play(*m)) {
            ++stats.rejected_move;
            publish_state(n, n);
        }
    }

    // ---- guest --------------------------------------------------------

    void resend() {
        if (pending) send(MoveProposal{confirmed(), to_uci(*pending)});
        if (resign_pending) send(ResignRequest{});
    }

    GameEnd guest_end() const {
        if (over(host_end)) return host_end;
        if (resign_pending) return {win_for(~me()), Ending::Resignation};
        return board_end(game);
    }

    void drop_pending() {
        if (!pending) return;
        game.undo();
        pending.reset();
    }

    // ---- guest: the host's clock --------------------------------------

    bool probe_due() const {
        if (!setup || over(end) || connection != Connection::Connected) return false;
        const bool bursting = setup->time_control.enabled() && burst < kBurstProbes;  // only a clock needs the estimate soon
        return source.now() - probe_at >= (bursting ? kBurstInterval : kProbeInterval);
    }

    void probe() {
        probe_at = source.now();
        ++burst;
        probes_out.push_back(ms(probe_at));
        if (probes_out.size() > kProbesOutstanding) probes_out.erase(probes_out.begin());
        send(TimeProbe{ms(probe_at)});
    }

    void on_reply(const TimeReply& r, ClockSource::TimePoint received) {
        const auto out = std::ranges::find(probes_out, r.t1);
        if (out == probes_out.end()) {  // not ours, or answered already
            ++stats.duplicates;
            return;
        }
        probes_out.erase(out);
        const std::int64_t t4 = ms(received);
        const Millis delay{(t4 - r.t1) - (r.t3 - r.t2)};
        if (delay < Millis::zero()) return;  // impossible: a confused host
        samples.push_back({Millis{((r.t2 - r.t1) + (r.t3 - t4)) / 2}, delay});
        if (samples.size() > kSamplesKept) samples.pop_front();
        ++samples_total;
    }

    // The kept sample with the shortest round trip: the least room for asymmetry.
    std::optional<Sample> best_sample() const {
        if (samples.empty()) return std::nullopt;
        return *std::ranges::min_element(samples, {}, &Sample::delay);
    }

    // A new host clock (a restart), or a new path to it: measure again.
    void forget_time() {
        samples.clear();
        probes_out.clear();
        burst = 0;
    }

    void on_state(const HostState& s, std::uint64_t msg_seq, ClockSource::TimePoint received) {
        if (msg_seq <= last_state_seq) {  // replayed or overtaken
            ++stats.duplicates;
            return;
        }
        int have = confirmed();
        if (s.from > have) {  // we missed some: ask from what we have
            ++stats.gaps;
            send(Hello{have});
            return;
        }
        last_state_seq = msg_seq;
        const bool first_setup = !setup;
        setup = s.setup;
        const std::vector<Move> before(game.moves().begin(), game.moves().end());
        const GameEnd end_before = end;

        for (std::size_t i = 0; i < s.moves.size(); ++i) {
            const int ply = s.from + static_cast<int>(i);
            if (ply < have) {
                ++stats.duplicates;
                continue;
            }
            const auto m = parse_uci(game.positions()[static_cast<std::size_t>(have)], s.moves[i]);
            if (pending && m == pending) {
                pending.reset();  // our move, confirmed
            } else {
                drop_pending();  // the host's log wins over our proposal
                if (!m || !game.play(*m)) {
                    ++stats.rejected_move;
                    break;
                }
            }
            ++have;
        }
        const int total = s.from + static_cast<int>(s.moves.size());
        if (pending && (s.rejected == have || over(s.result))) drop_pending();
        if (confirmed() > total) {  // the host has fewer moves than we thought: its log wins
            drop_pending();
            while (count(game) > total) game.undo();
        }
        host_end = s.result;
        if (over(host_end)) resign_pending = false;
        end = guest_end();
        host_clocks = s.clocks;
        clocks_at = received;
        if (const auto best = best_sample(); best && s.at) {
            // When the host read the clocks, on our clock; within a bound of the truth.
            const ClockSource::TimePoint read{Millis{*s.at} - best->offset};
            clocks_at = std::clamp(read, received - kMaxShift, received);
        }
        shift = std::chrono::duration_cast<Millis>(received - clocks_at);

        if (first_setup) {
            // Our first hello may have gone out before the host subscribed; the
            // host starts the clock when it hears one.
            send(Hello{confirmed()});
            notify([](SessionListener& l) { l.setup_received(); });
        }
        if (!std::ranges::equal(before, game.moves())) notify([](SessionListener& l) { l.moves_changed(); });
        notify([](SessionListener& l) { l.clocks_changed(); });
        if (end != end_before) notify([](SessionListener& l) { l.result_changed(); });
    }

    bool guest_play(const Move& m) {
        if (!setup || over(end) || pending || game.position().side_to_move() != me() || !game.play(m)) return false;
        pending = m;
        // Press our clock locally until the host's charge arrives.
        host_clocks = guest_clocks();
        if (host_clocks.running)
            (me() == Color::White ? host_clocks.white : host_clocks.black) += setup->time_control.increment;
        host_clocks.active = ~me();
        clocks_at = source.now();
        send(MoveProposal{confirmed(), to_uci(m)});
        end = guest_end();
        notify([](SessionListener& l) { l.moves_changed(); });
        notify([](SessionListener& l) { l.clocks_changed(); });
        if (over(end)) notify([](SessionListener& l) { l.result_changed(); });
        return true;
    }

    ClockState guest_clocks() const {
        ClockState c = host_clocks;
        if (c.running) {
            Millis& side = c.active == Color::White ? c.white : c.black;
            side = std::max(side - std::chrono::duration_cast<Millis>(source.now() - clocks_at), Millis::zero());
        }
        return c;
    }

    // ---- both ---------------------------------------------------------

    bool peer_silent() const {
        const bool joined = role == Role::Host ? guest_heard : setup.has_value();
        return joined && !over(end) && connection == Connection::Connected && source.now() - heard_at > kSilentAfter;
    }

    void update_silence() {
        if (peer_silent() == silent) return;
        silent = !silent;
        notify([](SessionListener& l) { l.connection_changed(); });
    }

    void on_connected() {
        connection = Connection::Connected;
        heard_at = source.now();  // the other side gets as long as after any message
        silent = false;
        notify([](SessionListener& l) { l.connection_changed(); });
        if (role == Role::Host) {
            send(Hello{count(game)});
            publish_state(count(game) - 1);  // the last move, in case it was lost while we were away
        } else {
            send(Hello{confirmed()});
            hello_at = source.now();
            burst = 0;
            resend();
        }
    }

    void on_disconnected() {
        connection = Connection::Reconnecting;
        silent = false;  // our own link is the news now
        notify([](SessionListener& l) { l.connection_changed(); });
    }

    void on_received(std::string_view wire) {
        const auto msg = decode(wire, invite, mac);
        if (!msg) {
            ++stats.bad_tag;
            return;
        }
        if (msg->from == role) return;  // our own, echoed by the broker
        const ClockSource::TimePoint received = source.now();
        heard_at = received;
        update_silence();
        if (role == Role::Host) on_guest(msg->payload, received);
        else if (std::holds_alternative<Hello>(msg->payload)) {
            forget_time();             // it may have restarted with a new clock
            send(Hello{confirmed()});  // the host is back: tell it what we have, resend what it may lack
            resend();
        } else if (const auto* s = std::get_if<HostState>(&msg->payload)) on_state(*s, msg->seq, received);
        else if (const auto* r = std::get_if<TimeReply>(&msg->payload)) on_reply(*r, received);
    }
};

Session::Session(Role role, Invite invite, Transport& transport, MacFn mac, const ClockSource& clock)
    : impl_(std::make_unique<Impl>(role, std::move(invite), transport, std::move(mac), clock)) {
    if (role == Role::Host) host(GameSetup{});
}

Session::~Session() = default;

void Session::host(const GameSetup& setup) {
    if (impl_->role != Role::Host) return;
    impl_->setup = setup;
    impl_->clock = ChessClock(setup.time_control, impl_->source);
}

HostSave Session::save(std::int64_t now_ms) const {
    const Impl& s = *impl_;
    const ClockState c = s.clocks_now();
    HostSave out{.invite = s.invite,
                 .setup = s.setup.value_or(GameSetup{}),
                 .moves = to_uci(s.game.moves()),
                 .result = s.end,
                 .clock_started = s.clock_started,
                 .white = c.white,
                 .black = c.black,
                 .active = c.active,
                 .running = c.running,
                 .seq = s.seq};
    if (c.running) out.deadline_ms = now_ms + (c.active == Color::White ? c.white : c.black).count();
    return out;
}

bool Session::restore(const HostSave& save, std::int64_t now_ms) {
    Impl& s = *impl_;
    if (s.role != Role::Host || save.invite != s.invite) return false;
    Game game;
    for (const std::string& uci : save.moves) {
        const auto m = parse_uci(game.position(), uci);
        if (!m || !game.play(*m)) return false;
    }
    host(save.setup);
    s.game = std::move(game);
    s.end = save.result;
    s.seq = save.seq + kSeqGapAfterRestart;
    s.clock_started = save.clock_started;
    if (s.clock_started) {
        ChessClock::Snapshot snap{{save.white, save.black}, save.active};
        if (save.running) snap.remaining[save.active == Color::White ? 0 : 1] = Millis(save.deadline_ms - now_ms);
        s.clock.start(save.active);
        s.clock.restore(snap);
        if (!save.running) s.clock.pause();
    }
    s.check_flag();  // it fell while the app was closed
    return true;
}

void Session::start() {
    const std::weak_ptr<Impl*> weak = impl_->self;
    Transport::Handlers h;
    h.connected = [weak] { if (auto p = weak.lock()) (*p)->on_connected(); };
    h.disconnected = [weak] { if (auto p = weak.lock()) (*p)->on_disconnected(); };
    h.received = [weak](std::string_view wire) { if (auto p = weak.lock()) (*p)->on_received(wire); };
    impl_->transport.start(room_topic(impl_->invite), std::move(h));
}

bool Session::play(const Move& m) {
    if (impl_->role == Role::Guest) return impl_->guest_play(m);
    impl_->check_flag();
    if (over(impl_->end) || impl_->game.position().side_to_move() != impl_->me()) return false;
    return impl_->host_play(m);
}

void Session::resign() {
    Impl& s = *impl_;
    if (over(s.end)) return;
    if (s.role == Role::Host) {
        s.finish({win_for(~s.me()), Ending::Resignation});
        return;
    }
    if (!s.setup) return;
    s.resign_pending = true;
    s.end = s.guest_end();
    s.send(ResignRequest{});
    s.notify([](SessionListener& l) { l.result_changed(); });
}

void Session::tick() {
    Impl& s = *impl_;
    if (s.role == Role::Host) {
        s.check_flag();
    } else if (!s.setup && s.connection == Connection::Connected && s.source.now() - s.hello_at >= kHelloRetry) {
        // A hello sent before the host subscribed is lost: say it again.
        s.send(Hello{s.confirmed()});
        s.hello_at = s.source.now();
    } else if (s.probe_due()) {
        s.probe();
    }
    s.update_silence();
}

const Game& Session::game() const { return impl_->game; }
std::optional<GameSetup> Session::setup() const { return impl_->setup; }
Color Session::my_color() const { return impl_->me(); }
ClockState Session::clocks() const {
    return impl_->role == Role::Host ? impl_->clocks_now() : impl_->guest_clocks();
}
GameEnd Session::result() const { return impl_->end; }
Connection Session::connection() const { return impl_->connection; }
const SessionStats& Session::stats() const { return impl_->stats; }
TimeSync Session::time_sync() const {
    const Impl& s = *impl_;
    TimeSync out{.samples = s.samples_total, .shift = s.shift};
    if (const auto best = s.best_sample()) {
        out.offset = best->offset;
        out.delay = best->delay;
    }
    return out;
}

bool Session::peer_silent() const { return impl_->peer_silent(); }
bool Session::joined() const { return impl_->role == Role::Host ? impl_->guest_heard : impl_->setup.has_value(); }

void Session::add_listener(SessionListener* l) { impl_->listeners.push_back(l); }
void Session::remove_listener(SessionListener* l) { std::erase(impl_->listeners, l); }

}  // namespace chess::online
