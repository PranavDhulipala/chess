# Track 12, part 2: production operations.
#
# chess_ops         structured logs, metrics (Prometheus text), traces, layered
#                   configuration, feature flags, health/readiness. Depends on
#                   nothing of ChessCpp; needs nlohmann-json.
#                   - prometheus-cpp, if found: the metrics backend (else built in)
#                   - opentelemetry-cpp, if found: the tracing backend (else built in)
# chess_ops_server  the parts that know chess_server's dependencies: the
#                   instrumented repository (metrics + drills on the database)
#                   and the engine monitor. Needs chess_storage.

find_package(nlohmann_json CONFIG QUIET)
if(NOT TARGET nlohmann_json::nlohmann_json)
    message(STATUS "nlohmann-json not found: skipping chess_ops (track 12 ops)")
    return()
endif()

add_library(chess_ops
    log.cpp
    metrics.cpp
    trace.cpp
    config.cpp
    flags.cpp
    health.cpp
)
target_include_directories(chess_ops PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_features(chess_ops PUBLIC cxx_std_23)
target_link_libraries(chess_ops PUBLIC chess_warnings Threads::Threads PRIVATE nlohmann_json::nlohmann_json)

find_package(prometheus-cpp CONFIG QUIET)
if(TARGET prometheus-cpp::core)
    target_sources(chess_ops PRIVATE metrics_prometheus.cpp)
    target_link_libraries(chess_ops PRIVATE prometheus-cpp::core)
    target_compile_definitions(chess_ops PRIVATE CHESSCPP_HAS_PROMETHEUS=1)
    message(STATUS "chess_ops: metrics backend prometheus-cpp")
else()
    message(STATUS "chess_ops: prometheus-cpp not found, built-in metrics registry")
endif()

find_package(opentelemetry-cpp CONFIG QUIET)
if(TARGET opentelemetry-cpp::trace)
    target_sources(chess_ops PRIVATE trace_otel.cpp)
    target_link_libraries(chess_ops PRIVATE opentelemetry-cpp::trace)
    target_compile_definitions(chess_ops PRIVATE CHESSCPP_HAS_OTEL=1)
    message(STATUS "chess_ops: tracing backend opentelemetry-cpp")
else()
    message(STATUS "chess_ops: opentelemetry-cpp not found, built-in span recorder")
endif()
set(CHESSCPP_HAS_OPS ON PARENT_SCOPE)

if(TARGET chess_storage)
    add_library(chess_ops_server instrumented_repository.cpp engine_monitor.cpp)
    target_link_libraries(chess_ops_server PUBLIC chess_ops chess_storage chess_engine)
endif()
