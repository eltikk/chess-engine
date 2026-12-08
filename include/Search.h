#pragma once

#include "Board.h"
#include "Move.h"
#include "MoveList.h"
#include "TranspositionTable.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>

class Search {
  public:
    struct IterationInfo {
        int depth;
        Move bestMove;
        int score;
        std::uint64_t nodes;
        std::uint64_t timeMs;
        std::uint64_t nps;
        // Table probes that found the position, whether or not its score was usable
        std::uint64_t ttHits;
        // Table probes whose stored score was returned without searching
        std::uint64_t ttCutoffs;
        // Null move searches, and those that failed high and pruned their node
        std::uint64_t nullMoveTries = 0;
        std::uint64_t nullMoveCutoffs = 0;
        // Whether the iteration started from an aspiration window
        bool aspiration = false;
        // Re-searches after the window failed high or low
        int failHighs = 0;
        int failLows = 0;
        // Late move searches made at reduced depth, and those repeated at full depth because they
        // beat alpha
        std::uint64_t reducedSearches = 0;
        std::uint64_t reducedResearches = 0;
        // Captures quiescence search skipped because they lose material
        std::uint64_t seePrunedCaptures = 0;
        // Nodes returned from their static evaluation by reverse futility pruning
        std::uint64_t reverseFutilityCutoffs = 0;
        // Quiet moves futility pruning skipped because the static evaluation is too far below alpha
        std::uint64_t futilityPrunedMoves = 0;
        // Quiet moves late move pruning skipped because they were ordered late at a shallow node
        std::uint64_t lateMovePrunedMoves = 0;
    };

    // A completed search of the root moves: the best move and its exact score
    struct RootResult {
        Move bestMove;
        int score;
        bool aspiration = false;
        int failHighs = 0;
        int failLows = 0;
    };

    using IterationCallback = std::function<void(const IterationInfo&)>;
    using Clock = std::chrono::steady_clock;

    static constexpr int maxSearchDepth = 64;
    static constexpr std::int64_t moveOverheadMs = 30;
    static constexpr std::uint64_t stopCheckInterval = 2048;

    // Iterations from this depth on search an aspiration window around the previous score
    static constexpr int aspirationMinDepth = 4;
    // Half-width of the first aspiration window; the margin doubles on each fail
    static constexpr int aspirationWindow = 25;

    // Null move searches are this many plies shallower than a normal move's search, and only nodes
    // with at least nullMoveMinDepth plies left try one
    static constexpr int nullMoveReduction = 2;
    static constexpr int nullMoveMinDepth = 3;

    // Late move reductions: at nodes with at least lateMoveReductionMinDepth plies left, quiet
    // moves ordered after the first lateMoveReductionMinMoves are first searched with a null window
    // at reduced depth, and again at full depth only if they beat alpha
    static constexpr int lateMoveReductionMinDepth = 3;
    static constexpr int lateMoveReductionMinMoves = 3;

    // Plies by which a late move's search is reduced at a node with depth plies left, where
    // moveNumber counts the node's moves from 1. Grows slowly with both, is one ply less at PV
    // nodes, and always leaves the reduced search at least one ply.
    static int lateMoveReduction(int depth, int moveNumber, bool pvNode);

    // Quiescence search outside check skips captures that static exchange evaluation scores below
    // -seePruningMargin, a pawn, unless they give check. Promotions are always searched, and so is
    // en passant, which never loses material.
    static constexpr int seePruningMargin = 100;

    // Reverse futility pruning: a non-PV node, not in check, with at most reverseFutilityMaxDepth
    // plies left returns its static evaluation less reverseFutilityMargin per ply left, without a
    // search, when that still reaches beta. The margin allows a lost pawn and some positional swing
    // per ply, but not a hanging piece; smaller margins delayed the mate after Win at Chess 1's
    // quiet queen sacrifice by two plies. Deeper nodes are left to null move pruning, which
    // searches.
    static constexpr int reverseFutilityMaxDepth = 3;
    static constexpr int reverseFutilityMargin = 160;

    // Futility pruning: a non-PV node with one ply left, not in check, skips quiet moves after the
    // first when its static evaluation plus futilityMargin does not exceed alpha. Moves that give
    // check or repeat a position are searched, and so is every move against a king with only pawns,
    // which keeps pawn endings free of the extra evaluation. Stalemating moves are searched if that
    // sum is negative; otherwise the draw cannot beat it and they may be skipped.
    //
    // The reply is then in quiescence search, where it can stand pat, so a skipped move scores at
    // most the evaluation after it. The margin has to cover what one quiet move adds to that. It
    // fell short for 26 of about a billion quiet moves from random games, none of which gained more
    // than 196, and king safety can add over 350 in constructed positions. A fail low that skipped
    // moves is therefore a guess and is not stored in the table, though like a reverse futility
    // cutoff it counts in the scores stored above it.
    //
    // With more plies left, not even the evaluation after the move bounds its score: a quiet threat
    // can win material two plies later.
    static constexpr int futilityMargin = 160;

    // Late move pruning: a non-PV node with at most lateMovePruningMaxDepth plies left, not in
    // check and with a piece to move, skips the quiet moves ordered after the first
    // lateMovePruningMoves(depth), counting every move before them whether searched or skipped.
    // Killers, checks and moves that repeat a position are searched, and so are stalemating moves
    // if alpha is negative. While every move searched so far is mated, no move is skipped.
    //
    // Nothing bounds what a skipped move scores: the rule only assumes that moves ordered this late
    // rarely beat alpha. A node that fails low after skipping one therefore returns alpha, the
    // weakest fail low, and like a futility fail low it is not stored in the table.
    static constexpr int lateMovePruningMaxDepth = 3;

    static constexpr int lateMovePruningMoves(int depth) { return 3 + depth * depth; }

    // No new iteration starts after the soft deadline; the hard deadline interrupts one in progress
    struct Limits {
        int depth = maxSearchDepth;
        Clock::time_point softDeadline = Clock::time_point::max();
        Clock::time_point hardDeadline = Clock::time_point::max();
        bool nullMovePruning = true;
        bool lateMoveReductions = true;
        bool seePruning = true;
        bool reverseFutilityPruning = true;
        bool futilityPruning = true;
        bool lateMovePruning = true;
    };

    // Once stopped is set, every search function returns at once and its score must be ignored
    struct Control {
        const std::atomic<bool>* stopRequested = nullptr;
        Clock::time_point hardDeadline = Clock::time_point::max();
        std::uint64_t checkCounter = 0;
        bool stopped = false;

        // Null move pruning makes scores inexact, so searches only use it when enabled here
        bool nullMovePruning = false;
        std::uint64_t nullMoveTries = 0;
        std::uint64_t nullMoveCutoffs = 0;

        // Late move reductions make scores inexact too, so they are likewise only used when enabled
        bool lateMoveReductions = false;
        std::uint64_t reducedSearches = 0;
        std::uint64_t reducedResearches = 0;

        // So does skipping losing captures in quiescence search
        bool seePruning = false;
        std::uint64_t seePrunedCaptures = 0;

        // And so does trusting the static evaluation well above beta
        bool reverseFutilityPruning = false;
        std::uint64_t reverseFutilityCutoffs = 0;

        // And so does skipping quiet moves well below alpha
        bool futilityPruning = false;
        std::uint64_t futilityPrunedMoves = 0;

        // And so does skipping quiet moves ordered late
        bool lateMovePruning = false;
        std::uint64_t lateMovePrunedMoves = 0;
    };

    // Quiet moves that caused a beta cutoff, two per ply, the most recent first
    using KillerTable = std::array<std::array<Move, 2>, maxSearchDepth>;

    // Scores of quiet moves that caused beta cutoffs, by side to move (1 for white), origin and
    // destination square
    using HistoryTable = std::array<std::array<std::array<int, 64>, 64>, 2>;

    // Quiet move ordering learned during one search and kept across its iterations
    struct MoveOrdering {
        // Below every capture and promotion that does not lose material, so history only orders
        // quiet moves
        static constexpr int maxHistory = 8192;

        KillerTable killers{};
        HistoryTable history{};

        // Rewards a quiet move that caused a beta cutoff, keeping the score within maxHistory
        void updateHistory(bool whiteToMove, const Move& move, int depth);
    };

    // Orders moves for searching, best first:
    //   1. the table move, if it is among them;
    //   2. captures and promotions that static exchange evaluation scores at 0 or more, or that
    //      lose at most the difference between a bishop and a knight (a near-equal exchange):
    //      promotion captures, then promotions from queen down, then captures, most valuable
    //      victim first and then least valuable attacker (MVV-LVA);
    //   3. quiet moves: the killers stored for ply, the most recent first, then the rest by
    //      history;
    //   4. captures and promotions that lose more material, the smallest loss first.
    // Moves of equal score keep the order they are given in.
    static void orderMoves(const Board& board, MoveList& moves, const Move& ttMove = Move{},
                           const MoveOrdering* ordering = nullptr, int ply = 0);

    // If given, historyPly is lowered to the ply of the earliest position a repetition draw in this
    // search relied on (negative for positions before the root), and clockPly to the ply of the
    // earliest position whose halfmove clock a fifty-move draw in this search relied on: the
    // position after the last capture or pawn move before that draw. afterNullMove marks the
    // reply to a null move, which may not pass again.
    static int negamax(Board& board, int depth, int ply = 0, int alpha = -1000000,
                       int beta = 1000000, std::uint64_t* nodes = nullptr,
                       std::uint64_t* qNodes = nullptr, TranspositionTable* tt = nullptr,
                       int* historyPly = nullptr, Control* control = nullptr,
                       MoveOrdering* ordering = nullptr, int* clockPly = nullptr,
                       bool afterNullMove = false);
    // Searches the root moves to the given depth, starting from a window of guess +/-
    // aspirationWindow and widening the failing side until the score falls inside it. Without a
    // guess, or with one near mate scores, the window is full. Leaves the best move first in moves.
    // Returns nothing if moves is empty or the search was stopped, even during a re-search.
    static std::optional<RootResult>
    searchRoot(Board& board, MoveList& moves, int depth, std::optional<int> guess,
               std::uint64_t* nodes = nullptr, std::uint64_t* qNodes = nullptr,
               TranspositionTable* tt = nullptr, Control* control = nullptr,
               MoveOrdering* ordering = nullptr);
    static std::optional<Move> findBestMove(Board& board, int maxDepth,
                                            const IterationCallback& onIteration = {});
    // Returns the best move of the last completed iteration, or a legal fallback move if none
    // completed. Returns nothing only when there are no legal moves. A given table keeps its
    // entries for later searches; otherwise the search uses a table of its own.
    static std::optional<Move> findBestMove(Board& board, const Limits& limits,
                                            const std::atomic<bool>* stopRequested,
                                            const IterationCallback& onIteration = {},
                                            TranspositionTable* tt = nullptr);

    // Time to spend on one move from the side to move's clock, always at least 1 ms
    static std::int64_t allocateTimeMs(std::int64_t timeMs, std::int64_t incMs,
                                       std::int64_t movesToGo);
};
