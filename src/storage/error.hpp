#pragma once
// Errors of the storage layer.
//
// Storage functions return std::expected<T, DbError> instead of throwing:
// a failed query is an expected event (disk full, constraint violated, server
// gone), and the caller should decide what to do with it. The error carries a
// *stable* code a program can switch on and a message for humans; the codes
// are part of the public API (see docs/api-design.md), the messages are not.

#include <expected>
#include <string>
#include <string_view>

namespace chess::storage {

enum class ErrorCode {
    Io,               // could not open / read / write the database
    Constraint,       // UNIQUE, NOT NULL, FOREIGN KEY ... violated
    Busy,             // the database is locked by another connection (retry later)
    NotFound,         // the requested row does not exist
    InvalidArgument,  // bad input: an illegal move, a malformed FEN, bad JSON
    Schema,           // a migration failed or the schema is newer than this program
    Timeout,          // e.g. no pooled connection became free in time
    Unavailable,      // a backend that was not compiled in, or a server that is down
    Internal,         // anything else (a bug, or an error we don't classify)
};

std::string_view to_string(ErrorCode code);

struct DbError {
    ErrorCode code = ErrorCode::Internal;
    std::string message;

    std::string what() const { return std::string(to_string(code)) + ": " + message; }
};

template <typename T>
using Result = std::expected<T, DbError>;

inline std::unexpected<DbError> fail(ErrorCode code, std::string message) {
    return std::unexpected(DbError{code, std::move(message)});
}

// Used by the exercise stubs so the starter compiles.
inline std::unexpected<DbError> not_implemented() {
    return fail(ErrorCode::Internal, "not implemented yet");
}

inline std::string_view to_string(ErrorCode code) {
    switch (code) {
    case ErrorCode::Io: return "io";
    case ErrorCode::Constraint: return "constraint";
    case ErrorCode::Busy: return "busy";
    case ErrorCode::NotFound: return "not_found";
    case ErrorCode::InvalidArgument: return "invalid_argument";
    case ErrorCode::Schema: return "schema";
    case ErrorCode::Timeout: return "timeout";
    case ErrorCode::Unavailable: return "unavailable";
    case ErrorCode::Internal: return "internal";
    }
    return "internal";
}

}  // namespace chess::storage
