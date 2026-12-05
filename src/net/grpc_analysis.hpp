#pragma once
// Track 8: the analysis gRPC service (proto/analysis.proto), backed by any
// IEngine: Stockfish through UciEngine in the app, a fake in the tests.
//
// Uses gRPC's synchronous API: gRPC runs each call on one of its own threads,
// and the handler blocks while the engine thinks. That is the simple choice
// and fine for a handful of concurrent calls; the callback API scales further
// at the cost of more state machines.
//
// Deadlines and cancellation: gRPC marks the ServerContext cancelled when the
// client's deadline passes or it cancels. The handlers poll for that while
// waiting on the engine, then stop the search instead of finishing work
// nobody will read.

#include <chrono>
#include <memory>
#include <string>

#include "analysis.grpc.pb.h"
#include "engine/engine.hpp"

namespace chess::net {

struct AnalysisServiceOptions {
    std::chrono::milliseconds default_movetime{200};
    std::chrono::milliseconds max_movetime{10'000};
    unsigned max_steps = 8;
    std::chrono::milliseconds poll{10};  // how often a waiting handler checks for cancellation
};

class AnalysisService final : public chesscpp::analysis::v1::Analysis::Service {
public:
    explicit AnalysisService(IEngine& engine, AnalysisServiceOptions options = {});

    grpc::Status BestMove(grpc::ServerContext* context, const chesscpp::analysis::v1::BestMoveRequest* request,
                          chesscpp::analysis::v1::BestMoveReply* reply) override;
    grpc::Status Analyze(grpc::ServerContext* context, const chesscpp::analysis::v1::AnalyzeRequest* request,
                         grpc::ServerWriter<chesscpp::analysis::v1::AnalysisUpdate>* writer) override;

private:
    // One search, abandoned (and the engine stopped) if the call is cancelled.
    // Fills *result, or returns the status to end the call with.
    grpc::Status search(grpc::ServerContext* context, SearchRequest request, SearchResult* result);

    IEngine& engine_;
    AnalysisServiceOptions options_;
};

// Fills a protobuf Line from an engine InfoLine.
void to_proto(const InfoLine& line, chesscpp::analysis::v1::Line* out);

}  // namespace chess::net
