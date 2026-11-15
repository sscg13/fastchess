#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.hpp>

#include <chess.hpp>

#include <cstdint>
#include <string>
#include <vector>

using namespace chess;

namespace {

std::uint64_t perft(Board& board, int depth) {
    if (depth == 0) return 1;

    Movelist moves;
    movegen::legalmoves(moves, board);

    if (depth == 1) return static_cast<std::uint64_t>(moves.size());

    std::uint64_t nodes = 0;

    for (const auto& move : moves) {
        board.makeMove(move);
        nodes += perft(board, depth - 1);
        board.unmakeMove(move);
    }

    return nodes;
}

std::vector<std::string> legalMoves(const Board& board) {
    Movelist moves;
    movegen::legalmoves(moves, board);

    std::vector<std::string> result;
    result.reserve(moves.size());

    for (const auto& move : moves) result.push_back(uci::moveToUci(move));

    return result;
}

bool contains(const std::vector<std::string>& moves, const std::string& move) {
    for (const auto& m : moves)
        if (m == move) return true;
    return false;
}

Board boardFrom(const std::string& fen) {
    Board board;
    REQUIRE(board.setFen(fen));
    return board;
}

}  // namespace

TEST_SUITE("Shatranj") {
    TEST_CASE("start position and perft") {
        Board board;

        CHECK(board.getFen() == "rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w - - 0 1");
        CHECK(board.getFen() == std::string(constants::STARTPOS));

        const std::string fen = board.getFen();
        const auto hash      = board.hash();

        CHECK(perft(board, 1) == 16);
        CHECK(perft(board, 2) == 256);
        CHECK(perft(board, 3) == 4176);
        CHECK(perft(board, 4) == 68122);

        // make/unmake has to restore the position exactly
        CHECK(board.getFen() == fen);
        CHECK(board.hash() == hash);
    }

    TEST_CASE("fen round trip") {
        const std::vector<std::pair<std::string, std::string>> cases = {
            {"rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w - - 0 1",
             "rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w - - 0 1"},
            {"1nbkqbnr/rppppppp/p7/3N4/8/8/PPPPPPPP/R1BKQBNR w - -",
             "1nbkqbnr/rppppppp/p7/3N4/8/8/PPPPPPPP/R1BKQBNR w - - 0 1"},
            {"qbbknnrr/pppppppp/8/8/8/8/PPPPPPPP/QKNNRBBR w - - 0 1",
             "qbbknnrr/pppppppp/8/8/8/8/PPPPPPPP/QKNNRBBR w - - 0 1"},
            {"1nbkqbnr/rppppppp/p7/3N4/8/8/PPPPPPPP/R1BKQBNR b - - 17 42",
             "1nbkqbnr/rppppppp/p7/3N4/8/8/PPPPPPPP/R1BKQBNR b - - 17 42"},
        };

        for (const auto& [input, expected] : cases) {
            Board board;
            REQUIRE(board.setFen(input));
            CHECK(board.getFen() == expected);

            // the formatted FEN has to be loadable again and stable
            Board reparsed;
            REQUIRE(reparsed.setFen(board.getFen()));
            CHECK(reparsed.getFen() == expected);
            CHECK(reparsed.hash() == board.hash());
        }
    }

    TEST_CASE("fen aliases and castling rejection") {
        Board canonical;
        REQUIRE(canonical.setFen("1nbkqbnr/rppppppp/p7/3N4/8/8/PPPPPPPP/R1BKQBNR w - -"));
        const std::string expected = canonical.getFen();

        Board alias;
        REQUIRE(alias.setFen("1nakfanr/rppppppp/p7/3N4/8/8/PPPPPPPP/R1AKFANR w - -"));
        CHECK(alias.getFen() == expected);

        Board castling;
        CHECK_FALSE(castling.setFen("rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w KQkq - 0 1"));
        CHECK_FALSE(castling.setFen("rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w q - 0 1"));

        Board no_castling;
        CHECK(no_castling.setFen("rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w - - 0 1"));

        Board bad_piece;
        CHECK_FALSE(bad_piece.setFen("xnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w - - 0 1"));

        // set960/chess960 are inert in shatranj
        CHECK_FALSE(canonical.chess960());
        const std::string before = canonical.getFen();
        canonical.set960(true);
        CHECK_FALSE(canonical.chess960());
        CHECK(canonical.getFen() == before);
    }

    TEST_CASE("ferz and alfil moves") {
        // ferz on d4: only the four adjacent diagonals
        Board ferz = boardFrom("7k/8/8/8/3Q4/8/8/K7 w - - 0 1");
        const auto ferz_moves = legalMoves(ferz);
        for (const auto& move : {"d4c3", "d4c5", "d4e3", "d4e5"}) CHECK(contains(ferz_moves, move));
        CHECK_FALSE(contains(ferz_moves, "d4d5"));
        CHECK_FALSE(contains(ferz_moves, "d4b2"));

        // alfil on d4 jumps over the pawns on c3/e3 and lands two squares away
        Board alfil = boardFrom("7k/8/8/8/3B4/2P1P3/8/K7 w - - 0 1");
        const auto alfil_moves = legalMoves(alfil);
        for (const auto& move : {"d4b2", "d4b6", "d4f2", "d4f6"}) CHECK(contains(alfil_moves, move));
        CHECK_FALSE(contains(alfil_moves, "d4c5"));
        CHECK_FALSE(contains(alfil_moves, "d4e5"));
        CHECK_FALSE(contains(alfil_moves, "d4c3"));
    }

    TEST_CASE("leaper checks cannot be blocked") {
        // black alfil c3 checks the white king e1. The alfil jumps, so d2 is
        // not a valid interposition, only capturing the alfil helps.
        Board alfil_check = boardFrom("k7/8/8/8/5B2/2b5/8/2R1K3 w - - 0 1");
        const auto alfil_moves = legalMoves(alfil_check);
        CHECK(alfil_check.inCheck());
        CHECK(contains(alfil_moves, "c1c3"));
        CHECK_FALSE(contains(alfil_moves, "f4d2"));
        CHECK(alfil_moves.size() == 6);

        // two ferzes check the king at once: only king moves are allowed, and
        // capturing one of the leapers is legal because the other does not
        // defend it.
        Board double_check = boardFrom("k7/8/8/5q2/4K3/3q4/8/1R6 w - - 0 1");
        const auto double_moves = legalMoves(double_check);
        CHECK(double_check.inCheck());
        CHECK(double_moves.size() == 8);
        CHECK(contains(double_moves, "e4d3"));
        CHECK(contains(double_moves, "e4f5"));
        CHECK_FALSE(contains(double_moves, "b1b2"));
    }

    TEST_CASE("pawns move one square and promote to ferz") {
        Board board = boardFrom("k7/4P3/8/8/8/8/4P3/4K3 w - - 0 1");
        const auto moves = legalMoves(board);

        CHECK(contains(moves, "e2e3"));
        CHECK_FALSE(contains(moves, "e2e4"));

        // e7e8q is the only promotion, the pawn is a ferz afterwards
        const Move promotion = uci::uciToMove(board, "e7e8q");
        CHECK(promotion != Move::NO_MOVE);
        REQUIRE(board.isLegal(promotion));
        CHECK(promotion.typeOf() == Move::PROMOTION);
        CHECK(promotion.promotionType() == PieceType::QUEEN);
        CHECK(uci::moveToUci(promotion) == "e7e8q");

        // every other promotion piece is rejected
        CHECK(uci::uciToMove(board, "e7e8r") == Move::NO_MOVE);
        CHECK(uci::uciToMove(board, "e7e8n") == Move::NO_MOVE);
        CHECK(uci::uciToMove(board, "e7e8b") == Move::NO_MOVE);

        // a bare promotion is normalised to the ferz
        const Move bare = uci::uciToMove(board, "e7e8");
        CHECK(bare != Move::NO_MOVE);
        CHECK(bare.typeOf() == Move::PROMOTION);
        CHECK(bare.promotionType() == PieceType::QUEEN);
        CHECK(board.isLegal(bare));

        board.makeMove(promotion);
        CHECK(board.at(Square::SQ_E8).type() == PieceType::QUEEN);
        CHECK(board.at(Square::SQ_E8).color() == Color::WHITE);
        CHECK(board.at(Square::SQ_E7) == Piece::NONE);
        CHECK(board.hash() == board.zobrist());

        Board undone = boardFrom("k7/4P3/8/8/8/8/8/4K3 w - - 0 1");
        const Move promo_undo = uci::uciToMove(undone, "e7e8q");
        undone.makeMove(promo_undo);
        undone.unmakeMove(promo_undo);
        CHECK(undone.getFen() == "k7/4P3/8/8/8/8/8/4K3 w - - 0 1");
        CHECK(undone.hash() == undone.zobrist());

        // black promotes on the first rank, also to a ferz
        Board black = boardFrom("k7/8/8/8/8/8/4p3/K7 b - - 0 1");
        const Move black_promo = uci::uciToMove(black, "e2e1q");
        REQUIRE(black.isLegal(black_promo));
        black.makeMove(black_promo);
        CHECK(black.at(Square::SQ_E1).type() == PieceType::QUEEN);
        CHECK(black.at(Square::SQ_E1).color() == Color::BLACK);
        CHECK(black.hash() == black.zobrist());
    }

    TEST_CASE("checkmate and stalemate are losses") {
        Board mate = boardFrom("7k/8/8/8/8/8/6R1/K6R b - - 0 1");
        CHECK(mate.inCheck());
        auto [mate_reason, mate_result] = mate.isGameOver();
        CHECK(mate_reason == GameResultReason::CHECKMATE);
        CHECK(mate_result == GameResult::LOSE);

        Board stalemate = boardFrom("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1");
        CHECK_FALSE(stalemate.inCheck());
        auto [stale_reason, stale_result] = stalemate.isGameOver();
        CHECK(stale_reason == GameResultReason::STALEMATE);
        CHECK(stale_result == GameResult::LOSE);
    }

    TEST_CASE("bare king loses after its reply") {
        // the side not to move is bare: it has already replied, so it loses
        Board win = boardFrom("6k1/8/8/8/8/8/8/R5K1 w - - 0 1");
        auto [reason_w, result_w] = win.isGameOver();
        CHECK(reason_w == GameResultReason::BARE_KING);
        CHECK(result_w == GameResult::WIN);

        // mirrored: black to move, white is bare
        Board win_black = boardFrom("r5k1/8/8/8/8/8/8/6K1 b - - 0 1");
        auto [reason_b, result_b] = win_black.isGameOver();
        CHECK(reason_b == GameResultReason::BARE_KING);
        CHECK(result_b == GameResult::WIN);

        // the bare side is to move: it first gets its reply, nothing is decided
        Board reply = boardFrom("6k1/8/8/8/8/8/8/R5K1 b - - 0 1");
        auto [reason_r, result_r] = reply.isGameOver();
        CHECK(reason_r == GameResultReason::NONE);
        CHECK(result_r == GameResult::NONE);

        // after a non-capturing reply the bare king has lost
        Board moved = reply;
        moved.makeMove(uci::uciToMove(moved, "g8h8"));
        auto [reason_m, result_m] = moved.isGameOver();
        CHECK(reason_m == GameResultReason::BARE_KING);
        CHECK(result_m == GameResult::WIN);

        // capturing the last enemy piece with the bare king draws (K vs K)
        Board rescue = boardFrom("6k1/6R1/8/8/8/8/8/K7 b - - 0 1");
        auto [reason_s, result_s] = rescue.isGameOver();
        CHECK(reason_s == GameResultReason::NONE);
        CHECK(result_s == GameResult::NONE);

        const Move capture = uci::uciToMove(rescue, "g8g7");
        REQUIRE(rescue.isLegal(capture));
        rescue.makeMove(capture);

        auto [reason_k, result_k] = rescue.isGameOver();
        CHECK(reason_k == GameResultReason::INSUFFICIENT_MATERIAL);
        CHECK(result_k == GameResult::DRAW);
    }

    TEST_CASE("kings only, seventy moves and threefold repetition") {
        Board kings = boardFrom("8/8/8/8/8/8/8/K6k w - - 0 1");
        auto [king_reason, king_result] = kings.isGameOver();
        CHECK(king_reason == GameResultReason::INSUFFICIENT_MATERIAL);
        CHECK(king_result == GameResult::DRAW);

        Board seventy = boardFrom("6k1/8/8/8/8/8/8/K7 w - - 140 80");
        auto [seventy_reason, seventy_result] = seventy.isGameOver();
        CHECK(seventy_reason == GameResultReason::SEVENTY_MOVE_RULE);
        CHECK(seventy_result == GameResult::DRAW);

        // checkmate has priority over the 140-ply rule
        Board mate_on_seventy = boardFrom("7k/8/8/8/8/8/6R1/K6R b - - 140 80");
        auto [mate_reason, mate_result] = mate_on_seventy.isGameOver();
        CHECK(mate_reason == GameResultReason::CHECKMATE);
        CHECK(mate_result == GameResult::LOSE);

        // chess "insufficient material" is not used: alfil or knight vs king
        // is a bare-king win in shatranj, not a draw
        Board alfil_vs_king = boardFrom("8/8/8/8/8/8/8/KB5k w - - 0 1");
        auto [alfil_reason, alfil_result] = alfil_vs_king.isGameOver();
        CHECK(alfil_reason == GameResultReason::BARE_KING);
        CHECK(alfil_result == GameResult::WIN);

        Board knight_vs_king = boardFrom("8/8/8/8/8/8/8/KN5k w - - 0 1");
        auto [knight_reason, knight_result] = knight_vs_king.isGameOver();
        CHECK(knight_reason == GameResultReason::BARE_KING);
        CHECK(knight_result == GameResult::WIN);

        // threefold repetition through a knight shuffle
        Board repeat;
        for (const auto& move : {"g1f3", "g8f6", "f3g1", "f6g8", "g1f3", "g8f6", "f3g1", "f6g8"}) {
            const Move m = uci::uciToMove(repeat, move);
            REQUIRE(repeat.isLegal(m));
            repeat.makeMove(m);
        }

        CHECK(repeat.isRepetition());
        auto [repeat_reason, repeat_result] = repeat.isGameOver();
        CHECK(repeat_reason == GameResultReason::THREEFOLD_REPETITION);
        CHECK(repeat_result == GameResult::DRAW);
    }
}
