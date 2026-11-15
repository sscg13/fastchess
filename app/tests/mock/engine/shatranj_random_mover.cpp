// Minimal deterministic UCI mock engine for shatranj.
//
// It implements the subset of UCI that fastchess uses (uci/isready/ucinewgame/
// position/go/stop/quit), keeps its own board from the "position" command and
// answers "go" with a random legal shatranj move. The move generation comes from
// the shatranj rules header, not from chess rules, so it can only ever return
// legal shatranj moves - which makes it usable as a reference engine in tests.
//
// The RNG is seeded with a fixed value so a run is reproducible. Options:
//   <number>            use this seed
//   --score-cp <n>      report this score instead of 0
//   --crash-after-go <n> exit on the n-th go command (-recover testing)
//   --pv-illegal        send an illegal move in the info pv (PV warning testing)

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "../../../shatranj/include/chess.hpp"

namespace {

using namespace chess;

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> tokens;
    std::istringstream stream(line);
    std::string token;

    while (stream >> token) tokens.push_back(token);

    return tokens;
}

// Applies the uci moves starting at `index`, ignoring anything that is not a
// legal shatranj move instead of corrupting the board.
void applyMoves(Board& board, const std::vector<std::string>& tokens, std::size_t index) {
    for (std::size_t i = index; i < tokens.size(); i++) {
        const Move move = uci::uciToMove(board, tokens[i]);

        if (move == Move::NO_MOVE || !board.isLegal(move)) {
            std::cerr << "info string ignoring illegal shatranj move " << tokens[i] << std::endl;
            continue;
        }

        board.makeMove(move);
    }
}

void setPosition(Board& board, const std::vector<std::string>& tokens) {
    if (tokens.size() < 2) return;

    if (tokens[1] == "startpos") {
        board = Board();

        const auto moves = std::find(tokens.begin(), tokens.end(), "moves");
        if (moves != tokens.end()) {
            applyMoves(board, tokens, static_cast<std::size_t>(std::distance(tokens.begin(), moves)) + 1);
        }

        return;
    }

    if (tokens[1] != "fen") return;

    // the fen ends at "moves" or at the end of the line
    std::size_t index = 2;
    std::string fen;

    while (index < tokens.size() && tokens[index] != "moves") {
        if (!fen.empty()) fen += " ";
        fen += tokens[index];
        index++;
    }

    Board parsed;

    if (!parsed.setFen(fen)) {
        std::cerr << "info string could not parse shatranj fen " << fen << std::endl;
        return;
    }

    board = parsed;

    if (index < tokens.size() && tokens[index] == "moves") {
        applyMoves(board, tokens, index + 1);
    }
}

Move randomMove(const Board& board, std::mt19937& rng) {
    Movelist moves;
    movegen::legalmoves(moves, board);

    if (moves.empty()) return Move::NO_MOVE;

    std::uniform_int_distribution<int> distribution(0, static_cast<int>(moves.size()) - 1);

    return moves[distribution(rng)];
}

}  // namespace

int main(int argc, char* argv[]) {
    unsigned int seed = 20260101;

    // --crash-after-go N makes the engine exit on the Nth go command, which is
    // used to exercise the -recover path of the tournament.
    int crash_after_go = 0;
    int go_count       = 0;
    int score_cp       = 0;
    bool pv_illegal    = false;

    for (int i = 1; i < argc; i++) {
        const std::string arg(argv[i]);

        if (arg == "--crash-after-go" && i + 1 < argc) {
            crash_after_go = std::atoi(argv[++i]);
        } else if (arg == "--score-cp" && i + 1 < argc) {
            score_cp = std::atoi(argv[++i]);
        } else if (arg == "--pv-illegal") {
            pv_illegal = true;
        } else {
            seed = static_cast<unsigned int>(std::strtoul(argv[i], nullptr, 10));
        }
    }

    std::mt19937 rng(seed);

    Board board;

    std::string line;

    while (std::getline(std::cin, line)) {
        const auto tokens = split(line);

        if (tokens.empty()) continue;

        if (tokens[0] == "uci") {
            std::cout << "id name shatranj_random_mover" << std::endl;
            std::cout << "id author fastchess" << std::endl;
            std::cout << "uciok" << std::endl;
        } else if (tokens[0] == "isready") {
            std::cout << "readyok" << std::endl;
        } else if (tokens[0] == "ucinewgame") {
            board = Board();
        } else if (tokens[0] == "position") {
            setPosition(board, tokens);
        } else if (tokens[0] == "go") {
            if (crash_after_go > 0 && ++go_count >= crash_after_go) {
                std::cerr << "info string crashing on purpose" << std::endl;
                return EXIT_FAILURE;
            }

            const Move move             = randomMove(board, rng);
            const auto move_string      = move == Move::NO_MOVE ? std::string("0000") : uci::moveToUci(move);
            const std::string pv_string = pv_illegal ? std::string("a1a1") : move_string;

            std::cout << "info depth 1 seldepth 1 score cp " << score_cp << " nodes 1 pv " << pv_string << std::endl;
            std::cout << "bestmove " << move_string << std::endl;
        } else if (tokens[0] == "quit") {
            return EXIT_SUCCESS;
        } else if (tokens[0] == "setoption" || tokens[0] == "debug" || tokens[0] == "ponderhit" ||
                   tokens[0] == "stop") {
            // not needed by the mock
        } else {
            std::cerr << "info string unknown command " << tokens[0] << std::endl;
        }
    }

    return EXIT_SUCCESS;
}
