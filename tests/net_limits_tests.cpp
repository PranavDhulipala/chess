// Track 11: the security limits added to chess_server's protocol stack
// (track 8's chess_net). Built into security_tests when chess_net exists.

#include <gtest/gtest.h>

#include <string>

#include "net/asio_util.hpp"
#include "net/codec.hpp"
#include "net/frame.hpp"
#include "net/http.hpp"

#include <openssl/ssl.h>

using namespace chess::net;

TEST(NetLimits, JsonMessagesCannotNestDeeply) {
    std::string deep = R"({"v":1,"type":"hello","x":)";
    deep += std::string(5000, '[') + std::string(5000, ']') + "}";
    auto r = decode_json(deep);
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("nested too deeply"), std::string::npos) << r.error();

    // Brackets inside strings are text, not nesting.
    auto chat = decode_json(R"({"v":1,"type":"no_such_type","text":"[[[[[[[[[[[[[["})");
    ASSERT_FALSE(chat);
    EXPECT_EQ(chat.error().find("nested"), std::string::npos) << chat.error();
}

TEST(NetLimits, HttpHeadWithTooManyHeadersIsRefused) {
    std::string head = "GET /api/live HTTP/1.1\r\n";
    for (int i = 0; i < 100; ++i) head += "X-" + std::to_string(i) + ": y\r\n";
    head += "\r\n";
    auto r = parse_http_request(head);
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("too many"), std::string::npos) << r.error();

    EXPECT_TRUE(parse_http_request("GET /api/live HTTP/1.1\r\nHost: x\r\n\r\n"));
}

TEST(NetLimits, FramesOverTheMaximumAreRejectedBeforeBuffering) {
    FrameDecoder decoder;  // DefaultMaxFrame = 64 KiB
    const std::string header{"\x7f\xff\xff\xff", 4};  // announces 2 GiB
    decoder.feed(header);
    EXPECT_FALSE(decoder.next());
    EXPECT_TRUE(decoder.failed());
}

TEST(NetLimits, ClientTlsContextIsHardened) {
    auto ctx = make_client_tls({});
    ASSERT_TRUE(ctx) << ctx.error();
    SSL_CTX* raw = (*ctx)->native_handle();
    EXPECT_EQ(SSL_CTX_get_min_proto_version(raw), TLS1_2_VERSION);
    EXPECT_NE(SSL_CTX_get_verify_mode(raw) & SSL_VERIFY_PEER, 0);
}
