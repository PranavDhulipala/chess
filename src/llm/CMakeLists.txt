# chess_llm: the language model's side of strategies (the planner, the move
# judge, the commentator). Talks to a model through ILanguageModel only: the
# app plugs in Ollama over HTTP (ui/ollama_model.*), tests plug in a fake.
# No Qt, no third-party libraries (JSON goes through app/json.hpp).
add_library(chess_llm
    board_text.cpp
    strategy_json.cpp
    planner.cpp
    judge.cpp
    commentary.cpp
)
target_include_directories(chess_llm PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(chess_llm PUBLIC chess_app PRIVATE chess_warnings)
