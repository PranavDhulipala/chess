/**
 * @file online_tests.cpp
 * @brief Online play: invites, signed messages, and two sessions playing over
 *        an in-memory broker that drops, duplicates, reorders, tampers,
 *        forges and replays.
 *
 * The HMAC is Qt's, the time a ManualClock, and the broker delivers only
 * when pump() is called, so every test is deterministic.
 */
#include <gtest/gtest.h>

#include <QMessageAuthenticationCode>
#include <deque>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/notation.hpp"
#include "online/invite.hpp"
#include "online/protocol.hpp"
#include "online/session.hpp"

using namespace chess;
using namespace chess::online;
using namespace std::chrono_literals;

namespace {

std::string hex(std::string_view bytes) {
    std::string out;
    for (const unsigned char c : bytes) out += std::format("{:02x}", c);
    return out;
}

std::string hmac(std::string_view key, std::string_view data) {
    const QByteArray tag = QMessageAuthenticationCode::hash(QByteArrayView(data.data(), qsizetype(data.size())),
                                                            QByteArrayView(key.data(), qsizetype(key.size())),
                                                            QCryptographicHash::Sha256);
    return {tag.constData(), static_cast<std::size_t>(tag.size())};
}

// ---------------------------------------------------------------------------
// The fake broker: one queue, delivered to every connected link on the
// topic (the sender included, as MQTT does) when pump() is called.
// ---------------------------------------------------------------------------

class FakeBroker {
public:
    class Link final : public Transport {
    public:
        explicit Link(FakeBroker& broker) : broker_(broker) {}
        void start(std::string topic, Handlers handlers) override {
            topic_ = std::move(topic);
            handlers_ = std::move(handlers);
        }
        void publish(std::string_view payload) override {
            if (up_) broker_.publish(topic_, std::string(payload));
        }
        bool connected() const override { return up_; }
        const std::string& topic() const { return topic_; }

    private:
        friend class FakeBroker;
        FakeBroker& broker_;
        std::string topic_;
        Handlers handlers_;
        bool up_ = false;
    };

    struct Msg {
        std::string topic;
        std::string bytes;
    };

    Link& add() { return *links_.emplace_back(std::make_unique<Link>(*this)); }
    void connect(Link& l) {
        l.up_ = true;
        if (l.handlers_.connected) l.handlers_.connected();
    }
    void disconnect(Link& l) {
        l.up_ = false;
        if (l.handlers_.disconnected) l.handlers_.disconnected();
    }

    // Faults, applied to the next published messages.
    int drop = 0;       // lose this many
    int duplicate = 0;  // deliver this many twice
    int hold = 0;       // keep this many back until release()
    std::function<void(std::string&)> tamper;  // rewrites the next one

    void release() {
        for (auto& m : held_) queue_.push_back(std::move(m));
        held_.clear();
    }
    void inject(const std::string& topic, std::string bytes) { queue_.push_back({topic, std::move(bytes)}); }
    // Everything published, as sent (before faults): material for replays.
    const std::vector<Msg>& log() const { return log_; }

    void pump() {
        for (int n = 0; !queue_.empty(); ++n) {
            ASSERT_LT(n, 10'000) << "the sessions never go quiet";
            const Msg m = std::move(queue_.front());
            queue_.pop_front();
            for (auto& l : links_)
                if (l->up_ && l->topic_ == m.topic && l->handlers_.received) l->handlers_.received(m.bytes);
        }
    }

private:
    void publish(const std::string& topic, std::string bytes) {
        log_.push_back({topic, bytes});
        if (drop > 0) { --drop; return; }
        if (tamper) {
            tamper(bytes);
            tamper = nullptr;
        }
        if (hold > 0) {
            --hold;
            held_.push_back({topic, std::move(bytes)});
            return;
        }
        if (duplicate > 0) {
            --duplicate;
            queue_.push_back({topic, bytes});
        }
        queue_.push_back({topic, std::move(bytes)});
    }

    std::vector<std::unique_ptr<Link>> links_;
    std::deque<Msg> queue_, held_;
    std::vector<Msg> log_;
};

/** Counts a session's callbacks. */
struct Counter final : SessionListener {
    int setup = 0, moves = 0, clocks = 0, result = 0, connection = 0;
    void setup_received() override { ++setup; }
    void moves_changed() override { ++moves; }
    void clocks_changed() override { ++clocks; }
    void result_changed() override { ++result; }
    void connection_changed() override { ++connection; }
};

std::vector<std::string> ucis(const Session& s) { return to_uci(s.game().moves()); }

/** A host (white unless told otherwise) and a guest in one room, both connected. */
struct Match {
    explicit Match(GameSetup setup = {}, bool connect = true) {
        host.host(setup);
        host.add_listener(&host_events);
        guest.add_listener(&guest_events);
        host.start();
        guest.start();
        if (connect) {
            broker.connect(host_link);
            broker.connect(guest_link);
            broker.pump();
        }
    }
    ~Match() {
        host.remove_listener(&host_events);
        guest.remove_listener(&guest_events);
    }

    // Plays a move by its UCI text and lets the broker deliver.
    bool play(Session& s, std::string_view uci) {
        const auto m = parse_uci(s.game().position(), uci);
        const bool ok = m && s.play(*m);
        broker.pump();
        return ok;
    }
    // A message signed with the room's secret, as if sent by `from`.
    std::string signed_msg(Role from, Payload p, std::uint64_t seq = 1000) const {
        return encode({from, seq, std::move(p)}, invite, hmac);
    }
    void inject(std::string bytes) {
        broker.inject(room_topic(invite), std::move(bytes));
        broker.pump();
    }
    void in_sync() const {
        EXPECT_EQ(ucis(host), ucis(guest));
        EXPECT_EQ(host.game().position().fen(), guest.game().position().fen());
        EXPECT_EQ(host.result(), guest.result());
        EXPECT_EQ(host.clocks(), guest.clocks());
    }

    ManualClock time;
    FakeBroker broker;
    Invite invite = make_invite();
    FakeBroker::Link& host_link = broker.add();
    FakeBroker::Link& guest_link = broker.add();
    Session host{Role::Host, invite, host_link, hmac, time};
    Session guest{Role::Guest, invite, guest_link, hmac, time};
    Counter host_events, guest_events;
};

const GameSetup Blitz{Color::White, {5min, 3s}};

}  // namespace

// ---------------------------------------------------------------------------
// The HMAC the tests use
// ---------------------------------------------------------------------------

TEST(OnlineHmac, QtGivesTheKnownSha256Tag) {
    EXPECT_EQ(hex(hmac("key", "The quick brown fox jumps over the lazy dog")),
              "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
}

// ---------------------------------------------------------------------------
// 1. Invites
// ---------------------------------------------------------------------------

TEST(OnlineInvite, LinkRoundTrips) {
    const Invite inv = make_invite();
    EXPECT_GE(inv.room.size() * 6, 64u);
    EXPECT_GE(inv.secret.size() * 6, 128u);
    const std::string link = invite_link(inv);
    EXPECT_EQ(link, std::string(DefaultPageUrl) + "#join=" + inv.room + "." + inv.secret);
    EXPECT_EQ(parse_invite(link), inv);
    EXPECT_EQ(parse_invite(invite_link(inv, "http://localhost:8000/chess.html")), inv);
    EXPECT_EQ(parse_invite("#join=" + inv.room + "." + inv.secret), inv);
    EXPECT_EQ(parse_invite("join=" + inv.room + "." + inv.secret), inv);
    EXPECT_EQ(parse_invite("  " + link + "\n"), inv);  // pasted with whitespace
    EXPECT_EQ(parse_invite("https://x.io/#broker=wss&join=" + inv.room + "." + inv.secret + "&x=1"), inv);
}

TEST(OnlineInvite, EveryInviteIsNew) {
    const Invite a = make_invite(), b = make_invite();
    EXPECT_NE(a.room, b.room);
    EXPECT_NE(a.secret, b.secret);
}

TEST(OnlineInvite, TopicNamesTheRoomButNeverTheSecret) {
    const Invite inv = make_invite();
    EXPECT_EQ(room_topic(inv), "chess/v1/" + inv.room);
    EXPECT_EQ(room_topic(inv).find(inv.secret), std::string::npos);
    Match m;
    EXPECT_EQ(m.host_link.topic(), room_topic(m.invite));
    for (const auto& msg : m.broker.log()) EXPECT_EQ(msg.bytes.find(m.invite.secret), std::string::npos);
}

TEST(OnlineInvite, ParseRejectsJunk) {
    const Invite inv = make_invite();
    const std::string room = inv.room, secret = inv.secret;
    for (const std::string& bad : {
             std::string{}, std::string("hello"), std::string("https://x.io/"), std::string("https://x.io/#join="),
             "https://x.io/?join=" + room + "." + secret,   // a query reaches the server: not ours
             "#join=" + room,                                // no secret
             "#join=" + room + ".",                          // empty secret
             "#join=." + secret,                             // empty room
             "#join=" + room + "." + secret.substr(0, 10),   // a short secret
             "#join=abc." + secret,                          // a short room
             "#join=" + room + "." + secret + "!",           // not URL-safe
             "#join=" + room + "." + secret + ".x",          // a dot in the secret
             "#rejoin=" + room + "." + secret,
         })
        EXPECT_EQ(parse_invite(bad), std::nullopt) << bad;
}

// ---------------------------------------------------------------------------
// 2. Messages and their tag
// ---------------------------------------------------------------------------

TEST(OnlineProtocol, EveryMessageRoundTrips) {
    const Invite inv = make_invite();
    const std::vector<Message> msgs = {
        {Role::Guest, 1, Hello{3}},
        {Role::Host, 2, Hello{0}},
        {Role::Guest, 3, MoveProposal{4, "e7e8q"}},
        {Role::Guest, 4, ResignRequest{}},
        {Role::Host, 5,
         HostState{Blitz, 2, {"g1f3", "b8c6"}, {290s, 301s, true, Color::White}, {Outcome::Ongoing, Ending::None}, 3}},
        {Role::Host, 6, HostState{{Color::Black, {}}, 0, {}, {}, {Outcome::Draw, Ending::Timeout}, {}}},
    };
    for (const Message& msg : msgs) {
        const std::string wire = encode(msg, inv, hmac);
        EXPECT_TRUE(wire.starts_with(R"({"v":1,"room":")" + inv.room + "\""));
        EXPECT_EQ(decode(wire, inv, hmac), msg) << wire;
    }
}

TEST(OnlineProtocol, DecodeRejectsForgedAndMalformed) {
    const Invite inv = make_invite();
    const std::string wire = encode({Role::Guest, 1, MoveProposal{0, "e7e5"}}, inv, hmac);
    const std::string body = wire.substr(0, wire.rfind('\n'));
    auto sign = [&](const std::string& b) { return b + "\n" + hex(hmac(inv.secret, b)); };
    ASSERT_TRUE(decode(sign(body), inv, hmac));  // the helper signs like encode()

    EXPECT_FALSE(decode("", inv, hmac));
    EXPECT_FALSE(decode(body, inv, hmac));                                    // no tag
    EXPECT_FALSE(decode(body + "\n" + std::string(64, '0'), inv, hmac));      // wrong tag
    EXPECT_FALSE(decode(wire, Invite{inv.room, make_invite().secret}, hmac)); // wrong secret
    EXPECT_FALSE(decode(wire + "x", inv, hmac));                              // tag tampered
    // Signed, but not a message: not JSON, wrong version, no seq, a role
    // that may not send this payload, a bad field.
    const std::string head = R"({"v":1,"room":")" + inv.room + R"(",)";
    for (const std::string_view rest : {
             R"("role":"guest","type":"resign"})",                // no seq
             R"("role":"host","seq":1,"type":"resign"})",         // the host doesn't send these
             R"("role":"guest","seq":1,"type":"state"})",         // nor the guest these
             R"("role":"guest","seq":1,"type":"move","ply":-1,"uci":"e7e5"})",
             R"("role":"guest","seq":1,"type":"move","ply":1.5,"uci":"e7e5"})",
             R"("role":"guest","seq":1,"type":"move","ply":1})",
             R"("role":"spy","seq":1,"type":"resign"})",
         })
        EXPECT_FALSE(decode(sign(head + std::string(rest)), inv, hmac)) << rest;
    EXPECT_FALSE(decode(sign("not json"), inv, hmac));
    const std::string v2 = R"({"v":2,"room":")" + inv.room + R"(","role":"guest","seq":1,"type":"resign"})";
    EXPECT_FALSE(decode(sign(v2), inv, hmac));
    EXPECT_TRUE(decode(sign(head + R"("role":"guest","seq":1,"type":"resign"})"), inv, hmac));
}

TEST(OnlineTag, TamperedPayloadIsDropped) {
    Match m;
    m.broker.tamper = [](std::string& b) { b.replace(b.find("e2e4"), 4, "e2e3"); };
    m.play(m.host, "e2e4");
    EXPECT_EQ(m.guest.stats().bad_tag, 1);
    EXPECT_EQ(m.host.stats().bad_tag, 1);  // its echo was tampered too
    EXPECT_TRUE(m.guest.game().moves().empty());
}

TEST(OnlineTag, WrongSecretIsDropped) {
    Match m;
    const Invite forger{m.invite.room, make_invite().secret};
    m.inject(encode({Role::Host, 99, HostState{{}, 0, {"e2e4"}, {}, {}, {}}}, forger, hmac));
    m.inject(encode({Role::Guest, 99, ResignRequest{}}, forger, hmac));
    EXPECT_EQ(m.guest.stats().bad_tag, 2);
    EXPECT_EQ(m.host.stats().bad_tag, 2);
    EXPECT_TRUE(m.guest.game().moves().empty());
    EXPECT_EQ(m.host.result().outcome, Outcome::Ongoing);
}

TEST(OnlineTag, AnotherRoomsMessageIsDropped) {
    Match m;
    // Right secret, another room: a message copied from one game to another.
    const Invite other{make_invite().room, m.invite.secret};
    m.inject(encode({Role::Guest, 99, ResignRequest{}}, other, hmac));
    EXPECT_EQ(m.host.stats().bad_tag, 1);
    EXPECT_EQ(m.host.result().outcome, Outcome::Ongoing);
}

TEST(OnlineTag, SpoofedRoleIsDropped) {
    Match m;
    // A guest message rewritten to claim the host sent it, tag kept.
    std::string wire;
    for (const auto& msg : m.broker.log())
        if (msg.bytes.find(R"("role":"guest")") != std::string::npos) wire = msg.bytes;
    ASSERT_FALSE(wire.empty());
    wire.replace(wire.find(R"("role":"guest")"), 14, R"("role":"host")");
    m.inject(wire);
    EXPECT_EQ(m.host.stats().bad_tag, 1);
    EXPECT_EQ(m.guest.stats().bad_tag, 1);
    m.inject("garbage");
    EXPECT_EQ(m.guest.stats().bad_tag, 2);
}

// ---------------------------------------------------------------------------
// 3. A whole game
// ---------------------------------------------------------------------------

TEST(OnlineGame, ScholarsMateEndsTheSameOnBothBoards) {
    Match m;
    ASSERT_TRUE(m.guest.setup());
    EXPECT_EQ(m.guest_events.setup, 1);
    EXPECT_EQ(m.host.my_color(), Color::White);
    EXPECT_EQ(m.guest.my_color(), Color::Black);
    EXPECT_EQ(m.host.connection(), Connection::Connected);
    EXPECT_EQ(m.guest.connection(), Connection::Connected);

    for (const auto& [side, uci] : std::vector<std::pair<Session*, std::string>>{
             {&m.host, "e2e4"}, {&m.guest, "e7e5"}, {&m.host, "f1c4"}, {&m.guest, "b8c6"},
             {&m.host, "d1h5"}, {&m.guest, "g8f6"}, {&m.host, "h5f7"}})
        ASSERT_TRUE(m.play(*side, uci)) << uci;

    m.in_sync();
    EXPECT_EQ(m.guest.game().moves().size(), 7u);
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::WhiteWins, Ending::Checkmate}));
    EXPECT_EQ(m.guest.result(), m.host.result());
    EXPECT_EQ(m.guest_events.setup, 1);
    EXPECT_EQ(m.guest_events.result, 1);
    EXPECT_EQ(m.host.stats().rejected_move + m.guest.stats().rejected_move, 0);
}

TEST(OnlineGame, GuestCanHostTheWhitePieces) {
    Match m({Color::Black, {}});
    EXPECT_EQ(m.guest.my_color(), Color::White);
    EXPECT_FALSE(m.play(m.host, "e7e5"));
    ASSERT_TRUE(m.play(m.guest, "e2e4"));
    ASSERT_TRUE(m.play(m.host, "e7e5"));
    m.in_sync();
}

TEST(OnlineGame, EachSideKnowsWhenTheOtherHasJoined) {
    Match m(Blitz, false);
    EXPECT_FALSE(m.host.joined());
    EXPECT_FALSE(m.guest.joined());
    m.broker.connect(m.host_link);
    m.broker.pump();
    EXPECT_FALSE(m.host.joined());  // nobody has opened the link yet
    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_TRUE(m.host.joined());
    EXPECT_TRUE(m.guest.joined());
}

TEST(OnlineGame, ConnectionStates) {
    Match m({}, false);
    EXPECT_EQ(m.guest.connection(), Connection::Connecting);
    EXPECT_FALSE(m.guest.setup());
    EXPECT_FALSE(m.play(m.guest, "e7e5"));  // no setup yet: it doesn't know its colour
    m.broker.connect(m.guest_link);         // the guest is first: nobody answers its hello
    m.broker.pump();
    EXPECT_EQ(m.guest.connection(), Connection::Connected);
    EXPECT_FALSE(m.guest.setup());
    m.broker.connect(m.host_link);  // the host's hello brings the guest's, and the setup
    m.broker.pump();
    EXPECT_TRUE(m.guest.setup());
    m.broker.disconnect(m.guest_link);
    EXPECT_EQ(m.guest.connection(), Connection::Reconnecting);
    EXPECT_EQ(m.guest_events.connection, 2);
}

// ---------------------------------------------------------------------------
// 4. The owner's scenario: the phone drops mid-game and comes back
// ---------------------------------------------------------------------------

TEST(OnlineReconnect, GuestAwayMissesAMoveAndGetsItExactlyOnce) {
    Match m(Blitz);  // the clock starts here, at the guest's hello
    m.time.advance(2s);
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.time.advance(3s);
    ASSERT_TRUE(m.play(m.guest, "e7e5"));
    m.in_sync();

    m.broker.disconnect(m.guest_link);  // the phone's WebSocket drops
    m.time.advance(4s);
    ASSERT_TRUE(m.play(m.host, "g1f3"));  // played while the phone is away
    EXPECT_EQ(m.guest.game().moves().size(), 2u);
    m.time.advance(10s);  // black's clock keeps running while it is away
    const int moves_before = m.guest_events.moves;

    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_EQ(ucis(m.guest), (std::vector<std::string>{"e2e4", "e7e5", "g1f3"}));
    EXPECT_EQ(m.guest_events.moves, moves_before + 1);  // applied once
    EXPECT_EQ(m.guest.stats().duplicates, 0);
    EXPECT_EQ(m.guest.stats().gaps, 0);
    EXPECT_EQ(m.guest.stats().rejected_move, 0);
    m.in_sync();
    // White: 300 - 2 + 3 - 4 + 3; black: 300 - 3 + 3, then 10 s away.
    EXPECT_EQ(m.host.clocks(), (ClockState{300s, 290s, true, Color::Black}));
    m.time.advance(1500ms);  // the guest runs black's clock itself between updates
    EXPECT_EQ(m.guest.clocks().black, 288500ms);
    m.in_sync();

    // Replaying the missed move's message changes nothing.
    for (const auto& msg : m.broker.log()) m.broker.inject(msg.topic, msg.bytes);
    m.broker.pump();
    EXPECT_EQ(m.guest.game().moves().size(), 3u);
    m.in_sync();

    // And the game goes on.
    ASSERT_TRUE(m.play(m.guest, "b8c6"));
    ASSERT_TRUE(m.play(m.host, "f1b5"));
    m.in_sync();
    EXPECT_EQ(m.host.game().moves().size(), 5u);
}

TEST(OnlineReconnect, HostRepublishesWhenItsConnectionComesBack) {
    Match m;
    m.broker.disconnect(m.host_link);
    ASSERT_TRUE(m.play(m.host, "d2d4"));  // published into the void
    EXPECT_TRUE(m.guest.game().moves().empty());
    m.broker.connect(m.host_link);
    m.broker.pump();
    m.in_sync();
    EXPECT_EQ(m.guest.game().moves().size(), 1u);
}

// ---------------------------------------------------------------------------
// 5. Duplicates, replays and gaps
// ---------------------------------------------------------------------------

TEST(OnlineRecovery, DuplicatesAndReplaysAreIdempotent) {
    Match m(Blitz);
    m.broker.duplicate = 2;
    ASSERT_TRUE(m.play(m.host, "e2e4"));  // the host's state twice
    ASSERT_TRUE(m.play(m.guest, "c7c5"));  // the guest's proposal twice
    EXPECT_GE(m.guest.stats().duplicates, 1);
    EXPECT_GE(m.host.stats().duplicates, 1);
    EXPECT_EQ(m.host.game().moves().size(), 2u);
    m.in_sync();

    // Every message so far, replayed (an eavesdropper with no secret can do this).
    const auto log = m.broker.log();
    for (const auto& msg : log) m.broker.inject(msg.topic, msg.bytes);
    m.broker.pump();
    m.in_sync();
    EXPECT_EQ(m.host.game().moves().size(), 2u);
    EXPECT_EQ(m.host.stats().bad_tag + m.guest.stats().bad_tag, 0);
    EXPECT_EQ(m.host.stats().rejected_move + m.guest.stats().rejected_move, 0);
}

TEST(OnlineRecovery, GapAsksForTheMissingMovesAndReorderIsHarmless) {
    Match m;
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    ASSERT_TRUE(m.guest.play(*parse_uci(m.guest.game().position(), "e7e5")));
    m.broker.hold = 1;  // the host's confirmation of it is late
    m.broker.pump();
    ASSERT_TRUE(m.play(m.host, "g1f3"));  // this arrives first: a gap for the guest
    EXPECT_EQ(m.guest.stats().gaps, 1);
    m.in_sync();
    m.broker.release();  // the late one is stale now
    m.broker.pump();
    EXPECT_EQ(m.guest.stats().duplicates, 1);
    EXPECT_EQ(m.guest.game().moves().size(), 3u);
    m.in_sync();
}

// ---------------------------------------------------------------------------
// 6. Illegal, out-of-turn and too-late moves
// ---------------------------------------------------------------------------

TEST(OnlineValidation, IllegalAndOutOfTurnProposalsAreRejected) {
    Match m;
    EXPECT_FALSE(m.play(m.guest, "e7e5"));  // white to move
    EXPECT_FALSE(m.play(m.host, "e2e5"));   // illegal
    m.inject(m.signed_msg(Role::Guest, MoveProposal{0, "e2e4"}));  // the guest playing white's move
    EXPECT_EQ(m.host.stats().rejected_move, 1);
    EXPECT_TRUE(m.host.game().moves().empty());

    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.inject(m.signed_msg(Role::Guest, MoveProposal{1, "e7e4"}));  // illegal
    m.inject(m.signed_msg(Role::Guest, MoveProposal{1, "zz"}));    // not a move
    m.inject(m.signed_msg(Role::Guest, MoveProposal{0, "d2d4"}));  // not the move played at ply 0
    EXPECT_EQ(m.host.stats().rejected_move, 4);
    EXPECT_EQ(m.host.game().moves().size(), 1u);
    m.in_sync();
}

TEST(OnlineValidation, NoMovesAfterTheEnd) {
    Match m;
    for (const auto uci : {"f2f3", "e7e5", "g2g4", "d8h4"}) {
        Session& mover = m.host.game().position().side_to_move() == Color::White ? m.host : m.guest;
        ASSERT_TRUE(m.play(mover, uci)) << uci;
    }
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::BlackWins, Ending::Checkmate}));
    m.in_sync();
    EXPECT_FALSE(m.play(m.host, "a2a3"));
    m.inject(m.signed_msg(Role::Guest, MoveProposal{4, "a7a6"}));
    EXPECT_EQ(m.host.stats().rejected_move, 1);
    EXPECT_FALSE(m.play(m.guest, "a7a6"));
    m.guest.resign();  // too late to resign as well
    m.broker.pump();
    EXPECT_EQ(m.guest.result(), (GameEnd{Outcome::BlackWins, Ending::Checkmate}));
    m.in_sync();
}

// ---------------------------------------------------------------------------
// 7. A lost proposal is resent after a reconnect
// ---------------------------------------------------------------------------

TEST(OnlineRecovery, LostProposalIsResentAndAppliedOnce) {
    Match m;
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.broker.drop = 1;
    ASSERT_TRUE(m.play(m.guest, "e7e5"));  // shown on the guest's board, never reaches the host
    EXPECT_EQ(m.guest.game().moves().size(), 2u);
    EXPECT_EQ(m.host.game().moves().size(), 1u);

    m.broker.disconnect(m.guest_link);
    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_EQ(ucis(m.host), (std::vector<std::string>{"e2e4", "e7e5"}));
    m.in_sync();

    // Another reconnect resends nothing: the move is confirmed.
    m.broker.disconnect(m.guest_link);
    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_EQ(m.host.game().moves().size(), 2u);
    EXPECT_EQ(m.host.stats().duplicates, 0);
    ASSERT_TRUE(m.play(m.host, "g1f3"));
    m.in_sync();
}

// ---------------------------------------------------------------------------
// 8. Time runs out while the guest is away
// ---------------------------------------------------------------------------

TEST(OnlineClock, TimeoutWhileGuestAwayReachesItOnReconnect) {
    Match m({Color::White, {1min, 0s}});
    m.time.advance(1s);
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.broker.disconnect(m.guest_link);
    m.time.advance(30s);
    m.host.tick();
    EXPECT_EQ(m.host.result().outcome, Outcome::Ongoing);
    m.time.advance(31s);
    m.host.tick();  // black's flag fell while it was away
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::WhiteWins, Ending::Timeout}));
    EXPECT_EQ(m.host.clocks(), (ClockState{59s, 0s, false, Color::Black}));
    EXPECT_EQ(m.guest.result().outcome, Outcome::Ongoing);

    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_EQ(m.guest.result(), (GameEnd{Outcome::WhiteWins, Ending::Timeout}));
    m.time.advance(5s);
    m.in_sync();  // stopped clocks: still equal later
    EXPECT_FALSE(m.play(m.guest, "e7e5"));
}

TEST(OnlineClock, LostGreetingsStillStartTheClockForTheSideToMove) {
    Match m(Blitz, false);
    m.broker.drop = 3;  // the host's hello and state and the guest's hello: each sent before the other subscribed
    m.broker.connect(m.host_link);
    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_FALSE(m.guest.setup());
    m.time.advance(5s);
    ASSERT_TRUE(m.play(m.host, "e2e4"));  // the host's first move brings the guest the setup
    ASSERT_TRUE(m.guest.setup());
    EXPECT_EQ(m.host.clocks(), (ClockState{5min + 3s, 5min, true, Color::Black}));
    m.in_sync();
}

TEST(OnlineClock, GuestRepeatsItsHelloUntilTheHostAnswers) {
    Match m({Color::Black, {5min, 3s}}, false);  // white is the guest: nothing happens until it hears
    m.broker.drop = 3;
    m.broker.connect(m.host_link);
    m.broker.connect(m.guest_link);
    m.broker.pump();
    m.guest.tick();
    m.broker.pump();
    EXPECT_FALSE(m.guest.setup());  // not yet: hellos are 2 s apart
    m.time.advance(2s);
    m.guest.tick();
    m.broker.pump();
    ASSERT_TRUE(m.guest.setup());
    EXPECT_EQ(m.guest.my_color(), Color::White);
    EXPECT_TRUE(m.host.clocks().running);  // the host heard it: white's time runs
    EXPECT_TRUE(m.play(m.guest, "e2e4"));
    m.in_sync();
}

TEST(OnlineClock, UntimedGameHasNoRunningClock) {
    Match m;
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.time.advance(1h);
    m.host.tick();
    EXPECT_EQ(m.host.result().outcome, Outcome::Ongoing);
    EXPECT_FALSE(m.guest.clocks().running);
    m.in_sync();
}

// ---------------------------------------------------------------------------
// 9. The host's state wins
// ---------------------------------------------------------------------------

TEST(OnlineClock, HostWinsWhenTheGuestMovesAfterItsFlagFell) {
    Match m({Color::White, {1min, 0s}});
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.time.advance(61s);  // the host hasn't ticked yet
    const int moves_before = m.guest_events.moves;
    EXPECT_TRUE(m.guest.play(*parse_uci(m.guest.game().position(), "e7e5")));  // shown at once...
    EXPECT_EQ(m.guest.game().moves().size(), 2u);
    m.broker.pump();  // ...and taken back: the host says black lost on time
    EXPECT_EQ(m.host.stats().rejected_move, 1);
    EXPECT_EQ(ucis(m.guest), (std::vector<std::string>{"e2e4"}));
    EXPECT_EQ(m.guest_events.moves, moves_before + 2);
    EXPECT_EQ(m.guest.result(), (GameEnd{Outcome::WhiteWins, Ending::Timeout}));
    m.in_sync();
}

TEST(OnlineClock, WhiteCanLoseOnTimeBeforeItsFirstMove) {
    Match m({Color::White, {1min, 0s}});
    m.time.advance(61s);
    m.host.tick();
    m.broker.pump();
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::BlackWins, Ending::Timeout}));
    m.in_sync();
}

// ---------------------------------------------------------------------------
// 10. Resigning
// ---------------------------------------------------------------------------

TEST(OnlineResign, GuestResigns) {
    Match m;
    ASSERT_TRUE(m.play(m.host, "e2e4"));
    m.guest.resign();
    EXPECT_EQ(m.guest.result(), (GameEnd{Outcome::WhiteWins, Ending::Resignation}));  // at once
    m.broker.pump();
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::WhiteWins, Ending::Resignation}));
    m.in_sync();
    EXPECT_EQ(m.host_events.result, 1);
}

TEST(OnlineResign, HostResigns) {
    Match m;
    m.host.resign();
    m.broker.pump();
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::BlackWins, Ending::Resignation}));
    m.in_sync();
}

TEST(OnlineResign, GuestResignationWhileAwayIsResent) {
    Match m;
    m.broker.disconnect(m.guest_link);
    m.guest.resign();
    m.broker.pump();
    EXPECT_EQ(m.host.result().outcome, Outcome::Ongoing);
    m.broker.connect(m.guest_link);
    m.broker.pump();
    EXPECT_EQ(m.host.result(), (GameEnd{Outcome::WhiteWins, Ending::Resignation}));
    m.in_sync();
}

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------

TEST(OnlineSession, TransportOutlivingTheSessionIsSafe) {
    ManualClock time;
    FakeBroker broker;
    const Invite inv = make_invite();
    auto& link = broker.add();
    {
        Session s(Role::Guest, inv, link, hmac, time);
        s.start();
    }
    broker.connect(link);  // calls into a session that is gone: ignored
    broker.inject(room_topic(inv), encode({Role::Host, 1, Hello{}}, inv, hmac));
    broker.pump();
    broker.disconnect(link);
}
