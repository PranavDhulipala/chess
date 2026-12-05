// Track 8: the analysis gRPC server, backed by Stockfish.
//
//   chess_analysis_grpc --engine /usr/games/stockfish [--listen 127.0.0.1:50051]
//
// Try it with grpcurl (no reflection: point it at the .proto), all on one line:
//   grpcurl -plaintext -import-path proto -proto analysis.proto
//     -d '{"fen":"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1","movetime_ms":300}'
//     127.0.0.1:50051 chesscpp.analysis.v1.Analysis/BestMove

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#include <grpcpp/grpcpp.h>

#include "engine/uci_engine.hpp"
#include "net/grpc_analysis.hpp"

namespace {
volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }
}  // namespace

int main(int argc, char** argv) {
    std::string engine_path;
    if (const char* env = std::getenv("CHESSCPP_STOCKFISH")) engine_path = env;
    std::string listen = "127.0.0.1:50051";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--engine" && i + 1 < argc) engine_path = argv[++i];
        else if (arg == "--listen" && i + 1 < argc) listen = argv[++i];
        else {
            std::cerr << "usage: chess_analysis_grpc [--engine PATH] [--listen HOST:PORT]\n";
            return 2;
        }
    }
    if (engine_path.empty()) {
        std::cerr << "no engine: pass --engine or set CHESSCPP_STOCKFISH\n";
        return 2;
    }
    chess::UciEngine::Options eo;
    eo.exe = engine_path;
    auto engine = chess::UciEngine::start(eo);
    if (!engine) {
        std::cerr << "engine: " << engine.error() << '\n';
        return 1;
    }
    chess::net::AnalysisService service(**engine);
    grpc::ServerBuilder builder;
    int port = 0;
    // Plaintext: put TLS in front (or use grpc::SslServerCredentials) beyond localhost.
    builder.AddListeningPort(listen, grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    if (!server || port == 0) {
        std::cerr << "can't listen on " << listen << '\n';
        return 1;
    }
    std::cout << "analysis service on " << listen << " (" << (*engine)->name() << ")\n";
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    server->Shutdown(std::chrono::system_clock::now() + std::chrono::seconds(2));
    return 0;
}
