# Track 8: networking.
#
# chess_net          the protocol, codecs, GameService, ChessServer, ChessClient,
#                    HTTP/WebSocket, UDP discovery, DNS. Needs Asio (track 5's
#                    chess_asio_engine), OpenSSL, nlohmann-json and chess_storage.
# chess_server       the server program          chess_client   the CLI client
# chess_net_proto    Protobuf codec (proto/chess.proto)      if Protobuf is found
# chess_grpc_analysis + chess_analysis_grpc: the gRPC analysis service
#                    (proto/analysis.proto)                   if gRPC is found
#
# Every dependency is optional: without one, the part that needs it is skipped
# with a message and the rest of ChessCpp still builds.

if(NOT CHESSCPP_HAS_ASIO)
    message(STATUS "Asio not found: skipping chess_net (track 8)")
    return()
endif()
if(NOT TARGET chess_storage)
    message(STATUS "chess_storage (SQLite) not built: skipping chess_net (track 8)")
    return()
endif()
find_package(OpenSSL QUIET)
find_package(nlohmann_json CONFIG QUIET)
if(NOT OpenSSL_FOUND OR NOT TARGET nlohmann_json::nlohmann_json)
    message(STATUS "OpenSSL or nlohmann-json not found: skipping chess_net (track 8)")
    return()
endif()
if(NOT TARGET chess_ops_server)
    message(STATUS "chess_ops (track 12) not built: skipping chess_net (track 8)")
    return()
endif()

add_library(chess_net
    frame.cpp
    codec_binary.cpp
    codec_json.cpp
    auth.cpp
    game_service.cpp
    http.cpp
    asio_util.cpp
    discovery.cpp
    server.cpp
    client.cpp
)
target_link_libraries(chess_net
    PUBLIC chess_core chess_storage chess_asio_engine chess_ops  # chess_ops: track 12 (metrics, logs, traces)
    PRIVATE chess_tls OpenSSL::SSL OpenSSL::Crypto nlohmann_json::nlohmann_json)  # chess_tls: track 11
if(MSVC)
    # Asio's coroutine-heavy translation units exceed the default object size.
    target_compile_options(chess_net PRIVATE /bigobj)
endif()
if(WIN32)
    target_link_libraries(chess_net PRIVATE ws2_32 mswsock)
endif()
set(CHESSCPP_HAS_NET ON PARENT_SCOPE)

add_executable(chess_server "${PROJECT_SOURCE_DIR}/apps/chess_server.cpp")
target_link_libraries(chess_server PRIVATE chess_net chess_ops_server)
# Track 12: the load generator (docs/labs/track12-ops.md).
add_executable(chess_load "${PROJECT_SOURCE_DIR}/apps/chess_load.cpp")
target_link_libraries(chess_load PRIVATE chess_net)
add_executable(chess_client "${PROJECT_SOURCE_DIR}/apps/chess_client.cpp")
target_link_libraries(chess_client PRIVATE chess_net)
# Lab (docs/labs/track08.md): Nagle's algorithm vs. TCP_NODELAY.
add_executable(lab_nagle "${PROJECT_SOURCE_DIR}/labs/track08/nagle.cpp")
target_link_libraries(lab_nagle PRIVATE chess_net)

# ---------------------------------------------------------------------------
# Protobuf: the same protocol, schema-first (compared with our codecs in the tests).
# ---------------------------------------------------------------------------
find_package(Protobuf QUIET)
if(Protobuf_FOUND AND TARGET protobuf::libprotobuf AND Protobuf_PROTOC_EXECUTABLE)
    set(_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(MAKE_DIRECTORY "${_gen}")
    set(_proto_dir "${PROJECT_SOURCE_DIR}/proto")
    add_custom_command(
        OUTPUT "${_gen}/chess.pb.cc" "${_gen}/chess.pb.h"
        COMMAND ${Protobuf_PROTOC_EXECUTABLE} --cpp_out=${_gen} -I ${_proto_dir} ${_proto_dir}/chess.proto
        DEPENDS "${_proto_dir}/chess.proto"
        COMMENT "protoc chess.proto")
    # Generated code is not ours to keep warning-free: it builds in its own
    # object library without chess_warnings, and its headers are SYSTEM
    # headers for our code.
    add_library(chess_net_proto_gen OBJECT "${_gen}/chess.pb.cc")
    target_include_directories(chess_net_proto_gen SYSTEM PUBLIC "${_gen}")
    target_link_libraries(chess_net_proto_gen PUBLIC protobuf::libprotobuf)
    add_library(chess_net_proto proto_codec.cpp)
    target_link_libraries(chess_net_proto PUBLIC chess_net chess_net_proto_gen)
    set(CHESSCPP_HAS_PROTOBUF ON PARENT_SCOPE)

    find_package(gRPC CONFIG QUIET)
    find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin)
    if(TARGET gRPC::grpc++ AND GRPC_CPP_PLUGIN)
        add_custom_command(
            OUTPUT "${_gen}/analysis.pb.cc" "${_gen}/analysis.pb.h" "${_gen}/analysis.grpc.pb.cc" "${_gen}/analysis.grpc.pb.h"
            COMMAND ${Protobuf_PROTOC_EXECUTABLE} --cpp_out=${_gen} --grpc_out=${_gen}
                    --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN} -I ${_proto_dir} ${_proto_dir}/analysis.proto
            DEPENDS "${_proto_dir}/analysis.proto"
            COMMENT "protoc + grpc_cpp_plugin analysis.proto")
        add_library(chess_grpc_gen OBJECT "${_gen}/analysis.pb.cc" "${_gen}/analysis.grpc.pb.cc")
        target_include_directories(chess_grpc_gen SYSTEM PUBLIC "${_gen}")
        target_link_libraries(chess_grpc_gen PUBLIC gRPC::grpc++ protobuf::libprotobuf)
        add_library(chess_grpc_analysis grpc_analysis.cpp)
        target_link_libraries(chess_grpc_analysis PUBLIC chess_engine chess_grpc_gen)
        add_executable(chess_analysis_grpc "${PROJECT_SOURCE_DIR}/apps/chess_analysis_grpc.cpp")
        target_link_libraries(chess_analysis_grpc PRIVATE chess_grpc_analysis)
        set(CHESSCPP_HAS_GRPC ON PARENT_SCOPE)
    else()
        message(STATUS "gRPC not found: skipping the gRPC analysis service (track 8; Linux: apt install libgrpc++-dev protobuf-compiler-grpc)")
    endif()
else()
    message(STATUS "Protobuf not found: skipping chess_net_proto and gRPC (track 8)")
endif()
