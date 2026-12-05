#include "net/grpc_analysis.hpp"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <optional>

#include "core/position.hpp"

namespace chess::net {

namespace v1 = chesscpp::analysis::v1;

namespace {

std::chrono::milliseconds clamp_movetime(std::uint32_t requested_ms, const AnalysisServiceOptions& o) {
    if (requested_ms == 0) return o.default_movetime;
    return std::min(std::chrono::milliseconds(requested_ms), o.max_movetime);
}

// Why a cancelled call ended: its deadline passed, or the client gave up.
grpc::Status cancelled_status(const grpc::ServerContext* context) {
    if (std::chrono::system_clock::now() >= context->deadline())
        return {grpc::StatusCode::DEADLINE_EXCEEDED, "deadline exceeded"};
    return {grpc::StatusCode::CANCELLED, "cancelled by the client"};
}

}  // namespace

void to_proto(const InfoLine& line, v1::Line* out) {
    out->set_depth(line.depth);
    out->set_multipv(line.multipv);
    out->set_mate(line.score.is_mate());
    out->set_score(line.score.value);
    for (const auto& m : line.pv) out->add_pv(m);
}

AnalysisService::AnalysisService(IEngine& engine, AnalysisServiceOptions options)
    : engine_(engine), options_(options) {}

grpc::Status AnalysisService::search(grpc::ServerContext* context, SearchRequest request, SearchResult* result) {
    // The engine answers on its own thread; this handler thread waits, waking
    // every `poll` to check whether anyone still wants the answer.
    struct Pending {
        std::mutex mutex;
        std::condition_variable done;
        std::optional<SearchOutcome> outcome;
    };
    auto pending = std::make_shared<Pending>();  // shared: the callback may outlive this call
    engine_.search_async(std::move(request), [pending](SearchOutcome outcome) {
        {
            std::lock_guard lock(pending->mutex);
            pending->outcome = std::move(outcome);
        }
        pending->done.notify_one();
    });
    std::unique_lock lock(pending->mutex);
    while (!pending->outcome) {
        if (context->IsCancelled()) {
            lock.unlock();
            engine_.stop();  // don't keep a core busy for a caller who left
            return cancelled_status(context);
        }
        pending->done.wait_for(lock, options_.poll);
    }
    if (!*pending->outcome) return {grpc::StatusCode::INTERNAL, "engine: " + pending->outcome->error()};
    *result = std::move(**pending->outcome);
    return grpc::Status::OK;
}

grpc::Status AnalysisService::BestMove(grpc::ServerContext* context, const v1::BestMoveRequest* request,
                                       v1::BestMoveReply* reply) {
    if (auto pos = Position::from_fen(request->fen()); !pos)
        return {grpc::StatusCode::INVALID_ARGUMENT, "invalid FEN: " + pos.error()};
    SearchRequest search_request;
    search_request.fen = request->fen();
    search_request.movetime = clamp_movetime(request->movetime_ms(), options_);
    search_request.multipv = std::max(1, static_cast<int>(request->multipv()));
    SearchResult result;
    if (auto status = search(context, std::move(search_request), &result); !status.ok()) return status;
    reply->set_bestmove(result.bestmove);
    for (const auto& line : result.lines) to_proto(line, reply->add_lines());
    return grpc::Status::OK;
}

grpc::Status AnalysisService::Analyze(grpc::ServerContext* context, const v1::AnalyzeRequest* request,
                                      grpc::ServerWriter<v1::AnalysisUpdate>* writer) {
    if (auto pos = Position::from_fen(request->fen()); !pos)
        return {grpc::StatusCode::INVALID_ARGUMENT, "invalid FEN: " + pos.error()};
    const unsigned steps = request->max_steps() == 0 ? options_.max_steps : std::min(request->max_steps(), options_.max_steps);
    // BEGIN SOLUTION(track8): Iterative deepening as a stream: search `steps` times, doubling the movetime (capped at max_movetime) each step, and Write() an AnalysisUpdate after each; stop with the search's status if it fails or the call is cancelled, and with CANCELLED if Write() fails (the client is gone).
    std::chrono::milliseconds movetime = clamp_movetime(request->first_movetime_ms(), options_);
    for (unsigned step = 1; step <= steps; ++step) {
        SearchRequest search_request;
        search_request.fen = request->fen();
        search_request.movetime = movetime;
        search_request.multipv = std::max(1, static_cast<int>(request->multipv()));
        SearchResult result;
        if (auto status = search(context, std::move(search_request), &result); !status.ok()) return status;

        v1::AnalysisUpdate update;
        update.set_step(step);
        update.set_movetime_ms(static_cast<std::uint32_t>(movetime.count()));
        update.set_bestmove(result.bestmove);
        for (const auto& line : result.lines) to_proto(line, update.add_lines());
        if (!writer->Write(update)) return {grpc::StatusCode::CANCELLED, "the client went away"};

        movetime = std::min(movetime * 2, options_.max_movetime);
    }
    return grpc::Status::OK;
    // STUB (void)context; (void)writer; (void)steps;
    // STUB return {grpc::StatusCode::UNIMPLEMENTED, "Analyze not implemented"};
    // END SOLUTION
}

}  // namespace chess::net
