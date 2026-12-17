#include <doctest/doctest.hpp>

#include <chess.hpp>

#include <cli/cli.hpp>
#include <game/pgn/pgn_builder.hpp>
#include <matchmaking/match/match.hpp>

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

// SAN of a single move, checked to be legal on the given position first.
std::string sanOf(const std::string& fen, const std::string& uci_move) {
    Board board = boardFrom(fen);

    const Move move = uci::uciToMove(board, uci_move);
    REQUIRE(move != Move::NO_MOVE);
    REQUIRE(board.isLegal(move));

    return uci::moveToSan(board, move);
}

// Removes PGN comments and collapses whitespace, so the move text can be
// compared without the per-move clock comments.
std::string normalizedMoveText(const std::string& pgn) {
    std::string out;
    bool in_comment = false;

    for (const char c : pgn) {
        if (c == '{') {
            in_comment = true;
        } else if (c == '}') {
            in_comment = false;
            out += ' ';
        } else if (!in_comment) {
            out += c;
        }
    }

    std::string collapsed;
    bool last_was_space = false;

    for (const char c : out) {
        const bool is_space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        if (is_space && last_was_space) continue;
        collapsed += is_space ? ' ' : c;
        last_was_space = is_space;
    }

    return collapsed;
}

fastchess::MatchData shatranjMatchData(const std::string& fen, const std::vector<std::string>& moves,
                                       chess::GameResult white_result, const std::string& reason) {
    fastchess::MatchData match;

    match.players.white.config.name = "white_engine";
    match.players.white.result      = white_result;
    match.players.black.config.name = "black_engine";
    match.players.black.result      = white_result == chess::GameResult::WIN    ? chess::GameResult::LOSE
                                      : white_result == chess::GameResult::LOSE ? chess::GameResult::WIN
                                                                                : chess::GameResult::DRAW;

    match.fen         = fen;
    match.reason      = reason;
    match.termination = fastchess::MatchTermination::NORMAL;

    for (const auto& move : moves) {
        match.moves.emplace_back(move, fastchess::Score{fastchess::ScoreType::CP, 0}, 1, 1, 1, 0);
    }

    return match;
}

std::string buildPgn(const fastchess::MatchData& match) {
    fastchess::config::Pgn pgn_config;
    pgn_config.site = "localhost";

    return fastchess::pgn::PgnBuilder(pgn_config, match, 1).get();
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

    TEST_CASE("bare king loses immediately unless it can legally counter-bare") {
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

        // bare side to move, enemy's sole piece is out of reach -> immediate loss
        Board unreachable = boardFrom("6k1/8/8/8/8/8/8/R5K1 b - - 0 1");
        auto [reason_u, result_u] = unreachable.isGameOver();
        CHECK(reason_u == GameResultReason::BARE_KING);
        CHECK(result_u == GameResult::LOSE);

        // bare side to move, enemy's sole piece is adjacent but defended by enemy king -> immediate loss
        Board defended = boardFrom("6k1/6R1/6K1/8/8/8/8/8 b - - 0 1");
        auto [reason_d, result_d] = defended.isGameOver();
        CHECK(reason_d == GameResultReason::BARE_KING);
        CHECK(result_d == GameResult::LOSE);

        // bare side to move, can capture one piece but enemy has >= 2 non-king pieces -> immediate loss
        Board multi_piece = boardFrom("6k1/5PR1/8/8/8/8/8/K7 b - - 0 1");
        auto [reason_p, result_p] = multi_piece.isGameOver();
        CHECK(reason_p == GameResultReason::BARE_KING);
        CHECK(result_p == GameResult::LOSE);

        // checkmate and stalemate still take priority over bare-king loss
        Board bared_and_mated = boardFrom("R6k/8/6K1/8/8/8/8/8 b - - 0 1");
        auto [reason_cm, result_cm] = bared_and_mated.isGameOver();
        CHECK(reason_cm == GameResultReason::CHECKMATE);
        CHECK(result_cm == GameResult::LOSE);

        Board bared_and_stalemated = boardFrom("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1");
        auto [reason_sm, result_sm] = bared_and_stalemated.isGameOver();
        CHECK(reason_sm == GameResultReason::STALEMATE);
        CHECK(result_sm == GameResult::LOSE);

        // bare side to move, enemy's sole piece is adjacent and undefended -> gets its counter-baring reply
        Board rescue = boardFrom("6k1/6R1/8/8/8/8/8/K7 b - - 0 1");
        auto [reason_s, result_s] = rescue.isGameOver();
        CHECK(reason_s == GameResultReason::NONE);
        CHECK(result_s == GameResult::NONE);

        // failing to capture the last enemy piece loses on the next ply
        Board missed = rescue;
        const Move blunder = uci::uciToMove(missed, "g8h8");
        REQUIRE(missed.isLegal(blunder));
        missed.makeMove(blunder);
        auto [reason_m, result_m] = missed.isGameOver();
        CHECK(reason_m == GameResultReason::BARE_KING);
        CHECK(result_m == GameResult::WIN);

        // capturing the last enemy piece with the bare king draws (K vs K)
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

    TEST_CASE("san uses the ferz as Q and the alfil as B") {
        // ferz on d4, only the adjacent diagonals are reachable
        CHECK(sanOf("7k/8/8/8/3Q4/8/8/K7 w - - 0 1", "d4e5") == "Qe5");
        CHECK(sanOf("7k/8/8/8/3Q4/8/8/K7 w - - 0 1", "d4c3") == "Qc3");

        // alfil on d4 jumps two squares; d4f6 attacks the black king on h8
        CHECK(sanOf("7k/8/8/8/3B4/8/8/K7 w - - 0 1", "d4f6") == "Bf6+");
        CHECK(sanOf("7k/8/8/8/3B4/8/8/K7 w - - 0 1", "d4b6") == "Bb6");
    }

    TEST_CASE("san captures") {
        // pawn captures diagonally forward, one square
        CHECK(sanOf("7k/8/8/3p4/4P3/8/8/K7 w - - 0 1", "e4d5") == "exd5");
        // ferz captures without disambiguation
        CHECK(sanOf("7k/8/8/4p3/3Q4/8/8/K7 w - - 0 1", "d4e5") == "Qxe5");
    }

    TEST_CASE("san disambiguation by file and by rank") {
        // two rooks reach d1, the files distinguish them
        CHECK(sanOf("7k/8/8/8/K7/8/8/R6R w - - 0 1", "a1d1") == "Rad1");
        CHECK(sanOf("7k/8/8/8/K7/8/8/R6R w - - 0 1", "h1d1") == "Rhd1");

        // two knights on the same file reach c3, the ranks distinguish them
        CHECK(sanOf("7k/8/8/1N6/8/8/8/1N5K w - - 0 1", "b1c3") == "N1c3");
        CHECK(sanOf("7k/8/8/1N6/8/8/8/1N5K w - - 0 1", "b5c3") == "N5c3");

        // a unique move needs no disambiguation
        CHECK(sanOf("7k/8/8/1N6/8/8/8/1N5K w - - 0 1", "b1d2") == "Nd2");
    }

    TEST_CASE("san promotion and check suffixes") {
        // the promoted piece is a ferz, written Q; the new ferz on e8 checks d7
        CHECK(sanOf("8/3kP3/8/8/8/8/8/K7 w - - 0 1", "e7e8q") == "e8=Q+");

        // rook mate in the corner
        CHECK(sanOf("7k/8/6K1/8/8/8/8/R7 w - - 0 1", "a1a8") == "Ra8#");

        // check but not mate keeps the + suffix
        CHECK(sanOf("7k/8/8/8/K7/8/8/R6R w - - 0 1", "h1h2") == "Rh2+");
    }

    TEST_CASE("pgn from the start position") {
        const auto match =
            shatranjMatchData(chess::constants::STARTPOS, {"e2e3", "e7e6", "g1f3", "g8f6", "f3g1", "f6g8"},
                              chess::GameResult::WIN, "black_engine is left with a bare king");

        const auto pgn = buildPgn(match);

        CHECK(pgn.find("[Variant \"Shatranj\"]") != std::string::npos);
        // chess opening classification must not show up in a shatranj game
        CHECK(pgn.find("[ECO") == std::string::npos);
        CHECK(pgn.find("[Opening") == std::string::npos);
        // startpos does not need SetUp/FEN
        CHECK(pgn.find("[SetUp") == std::string::npos);
        CHECK(pgn.find("[FEN") == std::string::npos);
        CHECK(pgn.find("[Result \"1-0\"]") != std::string::npos);

        const auto text = normalizedMoveText(pgn);
        CHECK(text.find("1. e3 e6 2. Nf3 Nf6 3. Ng1 Ng8 1-0") != std::string::npos);
    }

    TEST_CASE("pgn from a fen position keeps setup headers and move numbers") {
        // black to move in the 42nd move
        const auto match = shatranjMatchData("rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR b - - 0 42", {"e7e6", "e2e3"},
                                             chess::GameResult::DRAW, "Draw by bare kings (K vs K)");

        const auto pgn = buildPgn(match);

        CHECK(pgn.find("[Variant \"Shatranj\"]") != std::string::npos);
        CHECK(pgn.find("[SetUp \"1\"]") != std::string::npos);
        CHECK(pgn.find("[FEN \"rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR b - - 0 42\"]") != std::string::npos);
        CHECK(pgn.find("[Result \"1/2-1/2\"]") != std::string::npos);
        CHECK(pgn.find("[ECO") == std::string::npos);

        const auto text = normalizedMoveText(pgn);
        CHECK(text.find("42... e6 43. e3 1/2-1/2") != std::string::npos);
    }

    TEST_CASE("pgn writes a shatranj promotion as san") {
        const auto match = shatranjMatchData("8/3kP3/8/8/8/8/8/K7 w - - 0 1", {"e7e8q"}, chess::GameResult::WIN,
                                             "black_engine is left with a bare king");

        const auto pgn  = buildPgn(match);
        const auto text = normalizedMoveText(pgn);

        CHECK(text.find("1. e8=Q+ 1-0") != std::string::npos);
    }

    TEST_CASE("termination strings are exact and openbench safe") {
        using fastchess::Match;

        CHECK(Match::convertChessReason("White", GameResultReason::CHECKMATE) == "White mates");
        // stalemate is a loss for the stalemated side in shatranj
        CHECK(Match::convertChessReason("White", GameResultReason::STALEMATE) == "White wins by stalemate");
        // the colour argument of a bare king is the side that was bared
        CHECK(Match::convertChessReason("Black", GameResultReason::BARE_KING) == "Black is left with a bare king");
        CHECK(Match::convertChessReason("White", GameResultReason::SEVENTY_MOVE_RULE) == "Draw by 140-ply rule");
        CHECK(Match::convertChessReason("White", GameResultReason::INSUFFICIENT_MATERIAL) ==
              "Draw by bare kings (K vs K)");
        CHECK(Match::convertChessReason("White", GameResultReason::THREEFOLD_REPETITION) ==
              "Draw by 3-fold repetition");

        // OpenBench splits the "Finished game" line on ':' and classifies by
        // the "illegal"/"time" substrings, so a normal termination must not
        // contain either.
        const std::vector<GameResultReason> reasons = {GameResultReason::CHECKMATE,
                                                       GameResultReason::STALEMATE,
                                                       GameResultReason::BARE_KING,
                                                       GameResultReason::SEVENTY_MOVE_RULE,
                                                       GameResultReason::INSUFFICIENT_MATERIAL,
                                                       GameResultReason::THREEFOLD_REPETITION};

        for (const auto reason : reasons) {
            const std::string text = Match::convertChessReason("White", reason);
            CHECK(text.find(':') == std::string::npos);
            CHECK(text.find("illegal") == std::string::npos);
            CHECK(text.find("time") == std::string::npos);
        }
    }

    TEST_CASE("xboard post thinking line converts to uci info") {
        using fastchess::engine::UciEngine;

        const auto cp = UciEngine::xboardInfoToUci("  7  91  3  52894 f2f3 d7d6");
        CHECK(cp == "info depth 7 score cp 91 time 30 nodes 52894");
        const auto parsed = UciEngine::parseInfo(cp);
        CHECK(parsed.depth == 7);
        CHECK(parsed.time == 30);
        CHECK(parsed.nodes == 52894);
        REQUIRE(parsed.score.has_value());
        CHECK(parsed.score->type == fastchess::ScoreType::CP);
        CHECK(parsed.score->value == 91);

        const auto neg = UciEngine::xboardInfoToUci("12 -245 150 987654 e2e3");
        CHECK(neg == "info depth 12 score cp -245 time 1500 nodes 987654");

        CHECK(UciEngine::xboardInfoToUci("# comment line").empty());
        CHECK(UciEngine::xboardInfoToUci("move f2f3").empty());
        CHECK(UciEngine::xboardInfoToUci("feature done=1").empty());
    }

    TEST_CASE("shatranj 50move_to_70 engine config option defaults and parses") {
        fastchess::EngineConfiguration cfg;
        CHECK(cfg.xboard_50move_to_70 == "auto");

        const auto args = fastchess::cli::Args{
            "fastshatranj.exe",
            "-engine",
            "cmd=app/tests/mock/engine/dummy_engine",
            "name=Neb",
            "proto=xboard",
            "50move_to_70=on",
            "tc=10/1+0",
            "-engine",
            "cmd=app/tests/mock/engine/dummy_engine",
            "name=Other",
            "proto=xboard",
            "xboard_50move_to_70=off",
            "tc=10/1+0",
        };
        fastchess::cli::OptionsParser parser{args};
        const auto cfgs = parser.getEngineConfigs();
        REQUIRE(cfgs.size() == 2);
        CHECK(cfgs[0].xboard_50move_to_70 == "on");
        CHECK(cfgs[1].xboard_50move_to_70 == "off");
    }
}
