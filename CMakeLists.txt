cmake_minimum_required(VERSION 3.16)

project(ChessEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(chess_engine_core
    src/Board.cpp
    src/MagicBitboards.cpp
    src/MoveGenerator.cpp
    src/Perft.cpp
    src/Move.cpp
    src/Evaluation.cpp
    src/Search.cpp
    src/Zobrist.cpp
    src/TranspositionTable.cpp
)

target_include_directories(chess_engine_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_executable(chess_engine
    src/main.cpp
)

find_package(Threads REQUIRED)

target_link_libraries(chess_engine PRIVATE chess_engine_core Threads::Threads)

add_executable(chess_perft
    src/perft_main.cpp
)

target_link_libraries(chess_perft PRIVATE chess_engine_core)
include(CTest)

if(BUILD_TESTING)
    file(GLOB TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*Tests.cpp"
    )

    add_executable(chess_engine_tests
        tests/TestMain.cpp
        ${TEST_SOURCES}
    )

    target_link_libraries(chess_engine_tests PRIVATE chess_engine_core)

    target_include_directories(chess_engine_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
    )

    # Routes the search's calls to Evaluation::evaluate and MoveGenerator::hasLegalMove through
    # counters in FutilityPruningTests.cpp. Only the test executable is linked this way. Needs a
    # linker with --wrap, as on Linux; elsewhere the tests that count calls are left out.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(chess_engine_tests PRIVATE
            "LINKER:--wrap=_ZN10Evaluation8evaluateERK5Board"
            "LINKER:--wrap=_ZN13MoveGenerator12hasLegalMoveER5Board"
        )
        target_compile_definitions(chess_engine_tests PRIVATE COUNT_CALLS)
    endif()

    add_test(
        NAME chess_engine_tests
        COMMAND chess_engine_tests
    )

    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    add_test(
        NAME uci_integration
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/UCIIntegrationTests.py
                $<TARGET_FILE:chess_engine>
    )

endif()
