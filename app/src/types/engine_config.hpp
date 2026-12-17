#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <core/helper.hpp>
#include <game/timecontrol/timecontrol.hpp>
#include <types/enums.hpp>

#include <json.hpp>

namespace fastchess {

struct Limit {
    TimeControl::Limits tc;

    uint64_t nodes = 0;
    uint64_t plies = 0;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Limit, tc, nodes, plies)

NLOHMANN_JSON_SERIALIZE_ENUM(ProtocolType, {
                                               {ProtocolType::UCI, "uci"},
                                               {ProtocolType::XBOARD, "xboard"},
                                           })

struct EngineConfiguration {
    // the limit for the engines "go" command
    Limit limit;

    // engine name
    std::string name;

    // Path to engine
    std::string dir;

    // Engine binary name
    std::string cmd;

    // Custom args that should be sent
    std::string args;

    // Should process be restarted after every game
    bool restart = false;

    // UCI options
    std::vector<std::pair<std::string, std::string>> options;

    // Chess variant
    VariantType variant = VariantType::STANDARD;

    // Engine communication protocol (UCI or XBoard/CECP)
    ProtocolType proto = ProtocolType::UCI;

    // CECP 50-move -> 70-move halfmove-clock offset mode ("auto", "on", "off")
    std::string xboard_50move_to_70 = "auto";

    template <typename T, typename Predicate>
    std::optional<T> getOption(std::string_view option_name, Predicate transform) const {
        const auto it = std::find_if(options.begin(), options.end(),
                                     [&option_name](const auto& option) { return option.first == option_name; });

        if (it != options.end()) {
            return std::optional<T>(transform(it->second));
        }

        return std::nullopt;
    }

    std::filesystem::path getEnginePath() const {
        if (!dir.empty()) {
            return std::filesystem::path(dir) / cmd;
        }

        return std::filesystem::path(cmd);
    }
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(EngineConfiguration, name, dir, cmd, args, restart, options, limit,
                                                variant, proto, xboard_50move_to_70)

}  // namespace fastchess
