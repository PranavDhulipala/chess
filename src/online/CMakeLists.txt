# chess_online: playing a friend over a message relay (an MQTT broker). The
# invite, the signed messages and the session that keeps both boards and
# clocks in step. No Qt and no crypto of its own: the transport and the HMAC
# are injected, so it builds for the browser too and tests run on a fake broker.
add_library(chess_online
    invite.cpp
    protocol.cpp
    session.cpp
)
target_include_directories(chess_online PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(chess_online PUBLIC chess_app PRIVATE chess_warnings)
