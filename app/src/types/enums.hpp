#pragma once

namespace fastchess {

enum class NotationType { SAN, LAN, UCI };
enum class OrderType { RANDOM, SEQUENTIAL };
enum class FormatType { EPD, PGN, NONE };
enum class VariantType {
    STANDARD,
    FRC,
#ifdef BOARD_SHATRANJ
    SHATRANJ,
#endif
};
enum class ProtocolType { UCI, XBOARD };
enum class TournamentType { ROUNDROBIN, GAUNTLET };
enum class OutputType { FASTCHESS, CUTECHESS, NONE };

}  // namespace fastchess