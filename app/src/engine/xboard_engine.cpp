#include <engine/uci_engine.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include <core/helper.hpp>
#include <core/logger/logger.hpp>

namespace fastchess::engine {

namespace {

std::string_view trimLeft(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    return s;
}

std::string_view trimRight(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string_view trim(std::string_view s) { return trimRight(trimLeft(s)); }

// Strip optional leading CLI prompts like "> " emitted by Dabbaba before "feature ..."
std::string_view stripPrompt(std::string_view s) {
    s = trimLeft(s);
    while (!s.empty() && s.front() == '>') {
        s.remove_prefix(1);
        s = trimLeft(s);
    }
    return s;
}

bool startsWithWord(std::string_view line, std::string_view word) {
    if (line.size() < word.size() || line.compare(0, word.size(), word) != 0) {
        return false;
    }
    return line.size() == word.size() || std::isspace(static_cast<unsigned char>(line[word.size()])) ||
           line[word.size()] == '{';
}

bool lineHasFeatureDone1(std::string_view raw) {
    auto s = stripPrompt(raw);
    if (s.rfind("feature ", 0) != 0) return false;

    // Scan tokens outside quotes for done=1 (with optional trailing comma)
    bool in_quotes = false;
    std::size_t i  = 8;
    while (i < s.size()) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        const std::size_t start = i;
        while (i < s.size()) {
            if (s[i] == '"') {
                in_quotes = !in_quotes;
            } else if (!in_quotes && std::isspace(static_cast<unsigned char>(s[i]))) {
                break;
            }
            ++i;
        }
        auto tok = s.substr(start, i - start);
        while (!tok.empty() && tok.back() == ',') tok.remove_suffix(1);
        if (tok == "done=1") return true;
    }
    return false;
}

bool isXboardSearchTerminator(std::string_view raw, chess::Color stm) {
    const auto s = trim(raw);
    if (s.empty()) return false;
    if (s.rfind("move ", 0) == 0) return true;
    if (startsWithWord(s, "resign")) return true;
    if (startsWithWord(s, "1/2-1/2")) return true;
    // Only stop on self-loss concessions (e.g. Sjaak II's "0-1 {Bare king}" as White).
    // Ignore win claims by the side to move (e.g. stale/false mate or premature bare-king
    // claims from Dabbaba/Pulsar) so fastshatranj's rules engine stays authoritative.
    if (stm == chess::Color::WHITE && startsWithWord(s, "0-1")) return true;
    if (stm == chess::Color::BLACK && startsWithWord(s, "1-0")) return true;
    if (s.rfind("Illegal move", 0) == 0) return true;
    return false;
}

bool parseInt64(std::string_view s, int64_t& out) {
    if (s.empty()) return false;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && ptr == s.data() + s.size();
}

}  // namespace

void UciEngine::parseXboardFeatureLine(std::string_view raw) {
    auto s = stripPrompt(raw);
    if (s.rfind("feature ", 0) != 0) return;

    std::size_t i = 8;
    while (i < s.size()) {
        while (i < s.size() && (std::isspace(static_cast<unsigned char>(s[i])) || s[i] == ',')) ++i;
        if (i >= s.size()) break;

        const std::size_t key_start = i;
        while (i < s.size() && s[i] != '=' && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size() || s[i] != '=') {
            while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            continue;
        }
        const auto key = s.substr(key_start, i - key_start);
        ++i;  // skip '='

        std::string val;
        if (i < s.size() && s[i] == '"') {
            ++i;
            const std::size_t val_start = i;
            while (i < s.size() && s[i] != '"') ++i;
            val = std::string(s.substr(val_start, i - val_start));
            if (i < s.size() && s[i] == '"') ++i;
        } else {
            const std::size_t val_start = i;
            while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            auto v = s.substr(val_start, i - val_start);
            while (!v.empty() && v.back() == ',') v.remove_suffix(1);
            val = std::string(v);
        }

        if (key == "ping") {
            xboard_.ping = (val == "1");
        } else if (key == "setboard") {
            xboard_.setboard = (val == "1");
        } else if (key == "usermove") {
            xboard_.usermove = (val == "1");
        } else if (key == "reuse") {
            xboard_.reuse = (val != "0");
        } else if (key == "memory") {
            xboard_.memory = (val == "1");
        } else if (key == "smp") {
            xboard_.smp = (val == "1");
        } else if (key == "time") {
            xboard_.time = (val != "0");
        } else if (key == "colors") {
            xboard_.colors = (val != "0");
        } else if (key == "done") {
            if (val == "1") xboard_.done = true;
        } else if (key == "myname") {
            xboard_.myname = val;
            id_name_       = val;
        } else if (key == "variants") {
            xboard_.variants = val;
        }
    }
}

tl::expected<bool, std::string> UciEngine::startXboard() {
    xboard_                 = {};
    xboard_ping_seq_        = 0;
    xboard_position_loaded_ = false;
    xboard_engine_playing_  = false;
    xboard_level_sent_        = false;
    xboard_hm_offset_applied_ = false;
    xboard_sent_moves_        = 0;
    xboard_pending_move_.reset();
    xboard_resigned_ = false;
    xboard_result_claim_.reset();
    xboard_claim_reason_.clear();

    if (!writeEngine("xboard")) {
        return tl::make_unexpected("Couldn't write xboard to engine");
    }
    if (!writeEngine("protover 2")) {
        return tl::make_unexpected("Couldn't write protover 2 to engine");
    }

    setupReadEngine();
    // Wait for "feature ... done=1". If an old XBoard v1 engine never sends done=1,
    // wait up to 2s (or full startup time if done=0 was seen) and continue gracefully.
    bool saw_done0 = false;
    const auto res = process_.readOutputUntil(
        output_,
        [&](std::string_view line) {
            if (stripPrompt(line).rfind("feature ", 0) == 0) {
                parseXboardFeatureLine(line);
                if (line.find("done=0") != std::string_view::npos) saw_done0 = true;
                if (lineHasFeatureDone1(line)) return true;
            }
            return false;
        },
        std::min(getStartupTime(), std::chrono::milliseconds(5000)));

    if (res.code == process::Status::TIMEOUT && saw_done0) {
        // Engine explicitly asked for more startup time with done=0; wait the remainder.
        std::vector<process::Line> extra;
        process_.readOutputUntil(
            extra,
            [&](std::string_view line) {
                if (stripPrompt(line).rfind("feature ", 0) == 0) {
                    parseXboardFeatureLine(line);
                    if (lineHasFeatureDone1(line)) return true;
                }
                return false;
            },
            getStartupTime());
        output_.insert(output_.end(), extra.begin(), extra.end());
    } else if (res.code == process::Status::ERR) {
        return tl::make_unexpected("XBoard engine terminated during startup");
    }

    if (!realtime_logging_) {
        writeLog();
    }

    // Acknowledge standard CECP features we support
    if (xboard_.ping) writeEngine("accepted ping");
    if (xboard_.setboard) writeEngine("accepted setboard");
    if (xboard_.usermove) writeEngine("accepted usermove");
    if (xboard_.memory) writeEngine("accepted memory");
    if (xboard_.smp) writeEngine("accepted smp");
    if (!xboard_.variants.empty()) writeEngine("accepted variants");

    // Apply configured engine options once at startup
    for (const auto& [name, value] : config_.options) {
        if (name == "Hash" || name == "hash" || name == "memory") {
            if (xboard_.memory) writeEngine(fmt::format("memory {}", value));
        } else if (name == "Threads" || name == "threads" || name == "cores") {
            if (xboard_.smp) writeEngine(fmt::format("cores {}", value));
        } else if (name == "UCI_Variant" || name == "50move_to_70" || name == "xboard_50move_to_70") {
            // Handled internally by fastshatranj rather than as CECP engine options
            continue;
        } else if (value.empty()) {
            writeEngine(fmt::format("option {}", name));
        } else {
            writeEngine(fmt::format("option {}={}", name, value));
        }
    }

    if (xboard_.ping) {
        if (isreadyXboard(getStartupTime()).code != process::Status::OK) {
            return tl::make_unexpected("XBoard engine did not respond to initial ping");
        }
    }

    return true;
}

process::Result UciEngine::isreadyXboard(std::optional<ms> threshold) {
    const auto is_alive = process_.alive();
    if (!is_alive) return is_alive;

    if (!xboard_.ping) {
        return process::Result::OK();
    }

    const int seq           = ++xboard_ping_seq_;
    const std::string reply = fmt::format("pong {}", seq);

    if (!writeEngine(fmt::format("ping {}", seq))) {
        return process::Result::Error("failed to send ping");
    }

    setupReadEngine();
    std::vector<process::Line> out;
    const auto res = process_.readOutputUntil(
        out,
        [&](std::string_view line) {
            return trim(line) == reply;
        },
        threshold.value_or(getPingTime()));

    if (!realtime_logging_) {
        for (const auto& l : out) {
            Logger::readFromEngine(l.line, l.time, config_.name, l.std == process::Standard::ERR);
        }
    }

    return res;
}

void UciEngine::sendXboardLevel(const TimeControl& tc) {
    if (tc.isFixedTime()) {
        const double secs = static_cast<double>(tc.getFixedTime()) / 1000.0;
        writeEngine(fmt::format("st {:.3f}", secs));
        return;
    }

    const int mps          = tc.isMoves() ? tc.getMovesLeft() : 0;
    const int64_t total_ms = std::max<int64_t>(0, tc.getTimeLeft());
    const int64_t total_s  = total_ms / 1000;
    const int64_t mins     = total_s / 60;
    const int64_t secs     = total_s % 60;

    // Prefer integer minutes when exact (better compatibility with legacy sscanf parsers)
    const std::string base_str =
        (secs == 0 && mins > 0) ? fmt::format("{}", mins) : fmt::format("{}:{:02d}", mins, secs);

    const int64_t inc_ms = std::max<int64_t>(0, tc.getIncrement());
    const std::string inc_str =
        (inc_ms % 1000 == 0) ? fmt::format("{}", inc_ms / 1000) : fmt::format("{:.3f}", inc_ms / 1000.0);

    writeEngine(fmt::format("level {} {} {}", mps, base_str, inc_str));
}

bool UciEngine::refreshXboard() {
    LOG_TRACE_THREAD("Refreshing XBoard engine {}", config_.name);

    xboard_position_loaded_ = false;
    xboard_engine_playing_  = false;
    xboard_level_sent_        = false;
    xboard_hm_offset_applied_ = false;
    xboard_sent_moves_        = 0;
    xboard_pending_move_.reset();
    xboard_resigned_ = false;
    xboard_result_claim_.reset();
    xboard_claim_reason_.clear();

    if (!writeEngine("new")) return false;

#ifdef BOARD_SHATRANJ
    if (!writeEngine("variant shatranj")) return false;
#else
    if (config_.variant == VariantType::FRC) {
        if (!writeEngine("variant fischerandom")) return false;
    }
#endif

    if (!writeEngine("force")) return false;
    if (!writeEngine("easy")) return false;
    if (!writeEngine("post")) return false;

    if (config_.limit.plies > 0) {
        if (!writeEngine(fmt::format("sd {}", config_.limit.plies))) return false;
    }

    if (xboard_.ping) {
        return isreadyXboard(getUciNewGameTime()).code == process::Status::OK;
    }
    return process_.alive().code == process::Status::OK;
}

bool UciEngine::sendXboardMove(std::string_view move) {
    if (xboard_.usermove) {
        return writeEngine(fmt::format("usermove {}", move));
    }
    return writeEngine(std::string(move));
}

bool UciEngine::sendXboardEditPosition(const std::string& fen) {
    // Parse FEN placement and side to move for setboard=0 engines (e.g. ShaMax / Fairy-Max)
    const auto parts = str_utils::splitString(fen, ' ');
    if (parts.empty()) return false;

    const std::string_view placement = parts[0];
    const bool black_to_move         = parts.size() >= 2 && parts[1] == "b";

    std::vector<std::string> white_pieces;
    std::vector<std::string> black_pieces;

    int rank = 7;
    int file = 0;
    for (char ch : placement) {
        if (ch == '/') {
            --rank;
            file = 0;
        } else if (ch >= '1' && ch <= '8') {
            file += (ch - '0');
        } else if (std::isalpha(static_cast<unsigned char>(ch))) {
            const char sq_file = static_cast<char>('a' + file);
            const char sq_rank = static_cast<char>('1' + rank);
            char piece_char    = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            if (piece_char == 'F') piece_char = 'Q';
            if (piece_char == 'E' || piece_char == 'A') piece_char = 'B';
            std::string entry;
            entry.push_back(piece_char);
            entry.push_back(sq_file);
            entry.push_back(sq_rank);
            if (std::isupper(static_cast<unsigned char>(ch))) {
                white_pieces.push_back(std::move(entry));
            } else {
                black_pieces.push_back(std::move(entry));
            }
            ++file;
        }
    }

    // CECP edit mode: side to move is set by entering edit when that color is on move.
    if (black_to_move && xboard_.colors) {
        if (!writeEngine("black")) return false;
    }
    if (!writeEngine("edit")) return false;
    if (!writeEngine("#")) return false;
    for (const auto& p : white_pieces) {
        if (!writeEngine(p)) return false;
    }
    if (!writeEngine("c")) return false;
    for (const auto& p : black_pieces) {
        if (!writeEngine(p)) return false;
    }
    if (!writeEngine(".")) return false;

    return true;
}

bool UciEngine::useXboard70MoveOffset() const noexcept {
#ifdef BOARD_SHATRANJ
    if (!xboard_.setboard) return false;

    std::string mode = config_.xboard_50move_to_70;
    if (auto opt = config_.getOption<std::string>("50move_to_70", [](const std::string& v) { return v; })) {
        mode = *opt;
    } else if (auto opt2 = config_.getOption<std::string>("xboard_50move_to_70", [](const std::string& v) { return v; })) {
        mode = *opt2;
    }

    for (char& ch : mode) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (mode == "on" || mode == "true" || mode == "1") return true;
    if (mode == "off" || mode == "false" || mode == "0") return false;
    return xboard_.myname.rfind("Nebiyu", 0) == 0;
#else
    return false;
#endif
}

bool UciEngine::positionXboard(const std::vector<std::string_view>& moves, const std::string& fen,
                               const chess::Board* current_board) {
    xboard_pending_move_.reset();

    const bool offset_enabled = useXboard70MoveOffset() && current_board != nullptr;
    const int real_hm         = current_board ? static_cast<int>(current_board->halfMoveClock()) : 0;

    if (!xboard_position_loaded_) {
        if (offset_enabled && real_hm >= 40) {
            const int adjusted_hm = std::max(0, real_hm - 40);
            const int safe_fm     = std::max(static_cast<int>(current_board->fullMoveNumber()), (adjusted_hm + 2) / 2);
            const std::string reset_fen =
                fmt::format("{} {} {}", current_board->getFen(false), adjusted_hm, safe_fm);
            if (!writeEngine(fmt::format("setboard {}", reset_fen))) return false;
            xboard_hm_offset_applied_ = true;
            xboard_sent_moves_        = moves.size();
            xboard_position_loaded_   = true;
            return true;
        }

        if (fen != "startpos") {
            if (xboard_.setboard) {
                if (!writeEngine(fmt::format("setboard {}", fen))) return false;
            } else {
                if (!sendXboardEditPosition(fen)) return false;
            }
        }

        // Feed all opening/book moves in force mode
        for (std::string_view m : moves) {
            if (!sendXboardMove(m)) return false;
        }
        xboard_sent_moves_      = moves.size();
        xboard_position_loaded_ = true;
        return true;
    }

    if (offset_enabled) {
        if (real_hm < 40) {
            xboard_hm_offset_applied_ = false;
        } else if (!xboard_hm_offset_applied_) {
            if (xboard_engine_playing_) {
                if (!writeEngine("force")) return false;
                xboard_engine_playing_ = false;
            }
            const int adjusted_hm = std::max(0, real_hm - 40);
            const int safe_fm     = std::max(static_cast<int>(current_board->fullMoveNumber()), (adjusted_hm + 2) / 2);
            const std::string reset_fen =
                fmt::format("{} {} {}", current_board->getFen(false), adjusted_hm, safe_fm);
            if (!writeEngine(fmt::format("setboard {}", reset_fen))) return false;
            xboard_hm_offset_applied_ = true;
            xboard_sent_moves_        = moves.size();
            return true;
        }
    }

    // Engine is already in play: stash opponent's latest move(s) to send right after time/otim in goXboard()
    if (moves.size() > xboard_sent_moves_) {
        // Normally exactly 1 new move (opponent's reply). If multiple somehow accrued,
        // enter force mode, replay all but last, then let goXboard send the last.
        while (xboard_sent_moves_ + 1 < moves.size()) {
            if (xboard_engine_playing_) {
                if (!writeEngine("force")) return false;
                xboard_engine_playing_ = false;
            }
            if (!sendXboardMove(moves[xboard_sent_moves_])) return false;
            ++xboard_sent_moves_;
        }
        xboard_pending_move_ = std::string(moves.back());
    }

    return true;
}

bool UciEngine::goXboard(const TimeControl& our_tc, const TimeControl& enemy_tc, chess::Color stm) {
    xboard_stm_ = stm;
    if (!xboard_level_sent_) {
        sendXboardLevel(our_tc);
        xboard_level_sent_ = true;
    }

    if (xboard_.time && (our_tc.isTimed() || our_tc.isIncrement())) {
        const int64_t our_cs   = std::max<int64_t>(0, our_tc.getTimeLeft() / 10);
        const int64_t enemy_cs = std::max<int64_t>(0, enemy_tc.getTimeLeft() / 10);
        if (!writeEngine(fmt::format("time {}", our_cs))) return false;
        if (!writeEngine(fmt::format("otim {}", enemy_cs))) return false;
    }

    if (config_.limit.plies > 0) {
        if (!writeEngine(fmt::format("sd {}", config_.limit.plies))) return false;
    }

    if (!xboard_engine_playing_) {
        if (xboard_pending_move_.has_value()) {
            if (!sendXboardMove(*xboard_pending_move_)) return false;
            ++xboard_sent_moves_;
            xboard_pending_move_.reset();
        }
        xboard_engine_playing_ = true;
        return writeEngine("go");
    }

    // Engine is already playing its side: sending opponent's move starts the search directly!
    if (xboard_pending_move_.has_value()) {
        const std::string mv = std::move(*xboard_pending_move_);
        xboard_pending_move_.reset();
        ++xboard_sent_moves_;
        return sendXboardMove(mv);
    }

    return writeEngine("go");
}

process::Result UciEngine::waitMoveXboard(std::optional<ms> threshold) {
    setupReadEngine();
    xboard_resigned_ = false;
    xboard_result_claim_.reset();
    xboard_claim_reason_.clear();
    const auto stm = xboard_stm_;
    return process_.readOutputUntil(
        output_,
        [stm](std::string_view line) { return isXboardSearchTerminator(line, stm); },
        threshold.value_or(getPingTime()));
}

std::optional<std::string> UciEngine::bestmoveXboard(bool warn_on_error) const {
    const auto lines = getStdoutLines();
    if (lines.empty()) {
        if (warn_on_error) {
            Logger::print<Logger::Level::WARN>("Warning; No output from {}", config_.name);
        }
        return std::nullopt;
    }

    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        const auto s = trim((*it)->line);
        if (s.rfind("move ", 0) == 0) {
            auto rest = trimLeft(s.substr(5));
            // Take first whitespace-delimited token
            std::size_t end = 0;
            while (end < rest.size() && !std::isspace(static_cast<unsigned char>(rest[end]))) ++end;
            std::string mv(rest.substr(0, end));
            if (mv.empty()) return std::nullopt;

            // Normalize coordinate moves: lowercase, and map Shatranj ferz 'f' -> 'q'
            if (mv.size() == 4 || mv.size() == 5) {
                const bool looks_coord =
                    ((mv[0] >= 'a' && mv[0] <= 'h') || (mv[0] >= 'A' && mv[0] <= 'H')) &&
                    (mv[1] >= '1' && mv[1] <= '8') &&
                    ((mv[2] >= 'a' && mv[2] <= 'h') || (mv[2] >= 'A' && mv[2] <= 'H')) &&
                    (mv[3] >= '1' && mv[3] <= '8');
                if (looks_coord) {
                    std::transform(mv.begin(), mv.end(), mv.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#ifdef BOARD_SHATRANJ
                    if (mv.size() == 5 && mv[4] == 'f') {
                        mv[4] = 'q';
                    }
#endif
                }
            }
            return mv;
        }
        if (startsWithWord(s, "resign")) {
            xboard_resigned_ = true;
            return std::nullopt;
        }
        for (const std::string_view token : {"1/2-1/2", "1-0", "0-1"}) {
            if (startsWithWord(s, token)) {
                // Skip stale/false self-win claims (e.g. Dabbaba false mate / Pulsar premature bare king)
                if ((token == "1-0" && xboard_stm_ == chess::Color::WHITE) ||
                    (token == "0-1" && xboard_stm_ == chess::Color::BLACK)) {
                    continue;
                }
                xboard_result_claim_ = std::string(token);
                const auto lbrace    = s.find('{');
                const auto rbrace    = s.rfind('}');
                if (lbrace != std::string_view::npos && rbrace != std::string_view::npos && rbrace > lbrace + 1) {
                    xboard_claim_reason_ = std::string(trim(s.substr(lbrace + 1, rbrace - lbrace - 1)));
                }
                return std::nullopt;
            }
        }
    }

    if (warn_on_error) {
        Logger::print<Logger::Level::WARN>("Warning; No XBoard move found from {}. Last line was: {}", config_.name,
                                           lines.back()->line);
    }
    return std::nullopt;
}

std::string UciEngine::xboardInfoToUci(std::string_view raw) {
    // CECP post format: <ply> <score_cp> <time_cs> <nodes> [pv...]
    const auto s = trim(raw);
    if (s.empty() || !std::isdigit(static_cast<unsigned char>(s.front()))) return {};

    std::vector<std::string_view> tokens;
    std::size_t i = 0;
    while (i < s.size() && tokens.size() < 4) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        const std::size_t start = i;
        while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i > start) tokens.push_back(s.substr(start, i - start));
    }
    if (tokens.size() < 4) return {};

    int64_t depth = 0, score = 0, time_cs = 0, nodes = 0;
    if (!parseInt64(tokens[0], depth) || !parseInt64(tokens[1], score) || !parseInt64(tokens[2], time_cs) ||
        !parseInt64(tokens[3], nodes)) {
        return {};
    }
    if (depth < 0 || depth > 512 || time_cs < 0 || nodes < 0) return {};

    const int64_t time_ms = time_cs * 10;
    if (std::abs(score) >= 100000) {
        const int64_t mate_plies = std::max<int64_t>(1, 100000 - (std::abs(score) - 100000));
        const int64_t mate_moves = (mate_plies + 1) / 2;
        const int64_t signed_m   = score > 0 ? mate_moves : -mate_moves;
        return fmt::format("info depth {} score mate {} time {} nodes {}", depth, signed_m, time_ms, nodes);
    }

    return fmt::format("info depth {} score cp {} time {} nodes {}", depth, score, time_ms, nodes);
}

std::string UciEngine::lastInfoLineXboard() const {
    const auto lines = getStdoutLines();
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        auto uci = xboardInfoToUci((*it)->line);
        if (!uci.empty()) return uci;
    }
    return {};
}

void UciEngine::quitXboard() {
    if (!writeEngine("quit")) {
        LOG_WARN_THREAD("Failed to send quit to XBoard engine {}", config_.name);
    }
}

}  // namespace fastchess::engine
