#include "ai/ai_config.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

namespace rogue
{
    bool AiContextConfig::isViolationEnabled(const ViolationKind kind) const noexcept
    {
        if(!m_enabled) return false;

        switch(kind)
        {
        case ViolationKind::DirectedDiamond: return m_violationDirectedDiamond;
        case ViolationKind::DuplicateCall:   return m_violationDuplicateCall;
        case ViolationKind::PureLinearChain: return m_violationPureLinearChain;
        case ViolationKind::ShortFunction:   return m_violationShortFunction;

        default:                             return false;
        }
    }

    const AgentRole* AiConfig::findRole(const std::string_view roleName) const noexcept
    {
        const auto it{ m_roles.find(std::string{ roleName }) };
        return (it != m_roles.end()) ? &it->second : nullptr;
    }

    std::optional<std::string> AiConfig::resolveCommand(const AgentRole& role, const std::string_view commandKey) const
    {
        if(!isCommandAllowedForRole(role, commandKey)) return std::nullopt;

        const auto it{ m_commands.find(std::string{ commandKey }) };
        if(it == m_commands.end() || it->second.empty()) return std::nullopt;

        return it->second;
    }

    std::string_view trimConfigLine(std::string_view sv) noexcept
    {
        while(!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        {
            sv.remove_prefix(1ULL);
        }

        while(!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        {
            sv.remove_suffix(1ULL);
        }

        return sv;
    }

    bool parseTomlBoolValue(const std::string_view sv, const bool fallback) noexcept
    {
        if(sv == "true") return true;

        if(sv == "false") return false;

        return fallback;
    }

    uint32_t parseTomlU32Value(const std::string_view sv, const uint32_t fallback) noexcept
    {
        if(sv.empty()) return fallback;

        uint32_t out{ fallback };
        const auto res{ std::from_chars(sv.data(), sv.data() + sv.size(), out) };
        return (res.ec == std::errc{} && res.ptr == (sv.data() + sv.size())) ? out : fallback;
    }

    int32_t parseTomlI32Value(const std::string_view sv, const int32_t fallback) noexcept
    {
        if(sv.empty()) return fallback;

        int32_t out{ fallback };
        const auto res{ std::from_chars(sv.data(), sv.data() + sv.size(), out) };
        return (res.ec == std::errc{} && res.ptr == (sv.data() + sv.size())) ? out : fallback;
    }

    float parseTomlFloatValue(const std::string_view sv, const float fallback) noexcept
    {
        if(sv.empty()) return fallback;

        const std::string copy{ sv };
        char* endPtr{ nullptr };
        const float val{ std::strtof(copy.c_str(), &endPtr) };
        return (endPtr && endPtr != copy.c_str()) ? val : fallback;
    }

    std::string escapeTomlString(const std::string_view raw)
    {
        std::string out{};
        out.reserve(raw.size() + 8ULL);
        for (const char ch : raw)
        {
            switch(ch)
            {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;

            case '\t': out += "\\t";  break;
            default:   out.push_back(ch); break;
            }
        }
        return out;
    }

    std::string unescapeTomlString(std::string_view trimmedRaw)
    {
        if(trimmedRaw.size() >= 2ULL && trimmedRaw.front() == '"' && trimmedRaw.back() == '"')
        {
            trimmedRaw.remove_prefix(1ULL);
            trimmedRaw.remove_suffix(1ULL);
        }

        std::string out{};
        out.reserve(trimmedRaw.size());
        for(size_t i{ 0ULL }; i < trimmedRaw.size(); ++i)
        {
            if(trimmedRaw[i] == '\\' && (i + 1ULL) < trimmedRaw.size())
            {
                ++i;
                switch(trimmedRaw[i])
                {
                case '\\': out.push_back('\\'); break;
                case '"':  out.push_back('"');  break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;

                case 't':  out.push_back('\t'); break;
                default:   out.push_back(trimmedRaw[i]); break;
                }
            }
            else
            {
                out.push_back(trimmedRaw[i]);
            }
        }
        return out;
    }

    std::vector<std::string> parseTomlStringArray(std::string_view trimmedRaw)
    {
        std::vector<std::string> items{};
        if(trimmedRaw.size() < 2ULL || trimmedRaw.front() != '[' || trimmedRaw.back() != ']')
        {
            return items;
        }

        trimmedRaw.remove_prefix(1ULL);
        trimmedRaw.remove_suffix(1ULL);

        size_t pos{ 0ULL };
        while(pos < trimmedRaw.size())
        {
            while(pos < trimmedRaw.size() && (trimmedRaw[pos] == ' ' || trimmedRaw[pos] == '\t' || trimmedRaw[pos] == '\r' || trimmedRaw[pos] == '\n' || trimmedRaw[pos] == ','))
            {
                ++pos;
            }

            if(pos >= trimmedRaw.size()) break;

            if(trimmedRaw[pos] == '"')
            {
                ++pos;
                std::string unescaped{};
                while(pos < trimmedRaw.size())
                {
                    if(trimmedRaw[pos] == '\\' && (pos + 1ULL) < trimmedRaw.size())
                    {
                        ++pos;
                        switch(trimmedRaw[pos])
                        {
                        case '\\': unescaped.push_back('\\'); break;
                        case '"':  unescaped.push_back('"');  break;
                        case 'n':  unescaped.push_back('\n'); break;
                        case 'r':  unescaped.push_back('\r'); break;

                        case 't':  unescaped.push_back('\t'); break;
                        default:   unescaped.push_back(trimmedRaw[pos]); break;
                        }

                        ++pos;
                        continue;
                    }

                    if(trimmedRaw[pos] == '"')
                    {
                        ++pos;
                        break;
                    }

                    unescaped.push_back(trimmedRaw[pos++]);
                }
                items.push_back(std::move(unescaped));
            }
            else
            {
                const size_t comma{ trimmedRaw.find(',', pos) };
                std::string_view tok{
                    (comma == std::string_view::npos)
                        ? trimmedRaw.substr(pos)
                        : trimmedRaw.substr(pos, comma - pos)
                };
                while(!tok.empty() && (tok.back() == ' ' || tok.back() == '\t')) tok.remove_suffix(1ULL);

                if(!tok.empty()) items.emplace_back(tok);

                if(comma == std::string_view::npos) break;

                pos = comma + 1ULL;
            }
        }
        return items;
    }

    std::string formatTomlStringArray(const std::span<const std::string> items)
    {
        std::string out{ "[" };
        for(size_t i{ 0ULL }; i < items.size(); ++i)
        {
            if(i > 0ULL) out += ", ";

            out.push_back('"');
            out += escapeTomlString(items[i]);
            out.push_back('"');
        }
        out.push_back(']');

        return out;
    }

    std::optional<std::string> normalizeWorkspaceRelativePath(const std::string_view rawPath, const std::string_view workspaceRoot)
    {
        std::string slashed{ trimConfigLine(rawPath) };
        if(slashed.empty() || slashed == ".") return std::string{};

        std::replace(slashed.begin(), slashed.end(), '\\', '/');
        std::filesystem::path p{ slashed };

        if(p.is_absolute())
        {
            std::string rootSlashed{ workspaceRoot.empty() ? std::string{ "." } : std::string{ workspaceRoot } };
            std::replace(rootSlashed.begin(), rootSlashed.end(), '\\', '/');
            std::error_code ec{};
            std::filesystem::path rootPath{ rootSlashed };

            if(rootPath.is_relative())
            {
                const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
                if(!ec && !cwd.empty()) rootPath = cwd / rootPath;
            }

            p = p.lexically_normal().lexically_relative(rootPath.lexically_normal());
        }

        std::string norm{ p.lexically_normal().generic_string() };
        while(norm.starts_with("./")) norm.erase(0ULL, 2ULL);
        while(!norm.empty() && norm.back() == '/') norm.pop_back();

        if(norm == ".") return std::string{};

        if(norm == ".." || norm.starts_with("../") || (!norm.empty() && norm.front() == '/'))
        {
            return std::nullopt;
        }

        return norm;
    }

    bool pathMatchesRulePrefix(const std::string_view normalizedTarget, const std::string_view normalizedRule) noexcept
    {
        if(normalizedRule.empty() || normalizedTarget == normalizedRule) return true;

        return normalizedTarget.size() > normalizedRule.size() &&
               normalizedTarget.starts_with(normalizedRule) &&
               normalizedTarget[normalizedRule.size()] == '/';
    }

    PathPermission resolvePathPermission(
        const AgentRole& role,
        const std::string_view targetPath,
        const std::string_view workspaceRoot)
    {
        struct RuleGroup
        {
            const std::vector<std::string>* m_rules;
            PathPermission m_perm;
        };

        const std::array<RuleGroup, 3> groups{{
            { &role.m_writeDirs, PathPermission::ReadWrite },
            { &role.m_readDirs,  PathPermission::ReadOnly  },
            { &role.m_denyDirs,  PathPermission::Deny      },
        }};

        std::vector<std::string_view> rawInputs{};
        rawInputs.push_back(targetPath);
        for (const RuleGroup& g : groups)
        {
            for (const std::string& r : *g.m_rules) rawInputs.push_back(r);
        }

        std::vector<std::optional<std::string>> normalized{};
        normalized.reserve(rawInputs.size());
        for (const std::string_view raw : rawInputs)
        {
            normalized.push_back(normalizeWorkspaceRelativePath(raw, workspaceRoot));
        }

        if(!normalized.front().has_value())
        {
            return PathPermission::Deny;
        }

        const std::string_view normTarget{ *normalized.front() };

        bool matched{ false };
        size_t bestLen{ 0ULL };
        PathPermission bestPerm{ PathPermission::Deny };

        size_t cursor{ 1ULL };
        for (const RuleGroup& g : groups)
        {
            for(size_t i{ 0ULL }; i < g.m_rules->size(); ++i, ++cursor)
            {
                if(!normalized[cursor].has_value()) continue;

                const std::string_view normRule{ *normalized[cursor] };
                if(!pathMatchesRulePrefix(normTarget, normRule)) continue;

                const size_t ruleLen{ normRule.size() };
                if(!matched || ruleLen > bestLen)
                {
                    matched = true;
                    bestLen = ruleLen;
                    bestPerm = g.m_perm;
                }
                else if(ruleLen == bestLen && static_cast<uint8_t>(g.m_perm) < static_cast<uint8_t>(bestPerm))
                {
                    bestPerm = g.m_perm;
                }
            }
        }

        if(!matched)
        {
            return (role.m_readDirs.empty() && role.m_writeDirs.empty() && role.m_denyDirs.empty())
                ? PathPermission::ReadOnly
                : PathPermission::Deny;
        }

        return bestPerm;
    }

    bool canRoleReadPath(
        const AgentRole& role,
        const std::string_view targetPath,
        const std::string_view workspaceRoot)
    {
        return resolvePathPermission(role, targetPath, workspaceRoot) != PathPermission::Deny;
    }

    bool canRoleWritePath(
        const AgentRole& role,
        const std::string_view targetPath,
        const std::string_view workspaceRoot)
    {
        return resolvePathPermission(role, targetPath, workspaceRoot) == PathPermission::ReadWrite;
    }

    bool isCommandAllowedForRole(const AgentRole& role, const std::string_view commandKey) noexcept
    {
        if(commandKey.empty()) return false;

        for (const std::string& allowed : role.m_allowedCommands)
        {
            if(allowed == commandKey) return true;
        }

        return false;
    }

    bool llmEngineConfigRequiresReload(const LlmEngineConfig& a, const LlmEngineConfig& b) noexcept
    {
        return a.m_modelPath != b.m_modelPath ||
               a.m_maxContextTokens != b.m_maxContextTokens ||
               a.m_threads != b.m_threads ||
               a.m_gpuLayers != b.m_gpuLayers;
    }

    std::filesystem::path resolveAiConfigPath(const std::filesystem::path& workspaceRoot)
    {
        const std::filesystem::path base{ workspaceRoot.empty() ? std::filesystem::path{ "." } : workspaceRoot };
        return base / ".spectre" / "ai.toml";
    }

    AiConfig makeDefaultAiConfig()
    {
        AiConfig cfg{};
        cfg.m_commands["build"] = "bazel build //...";
        cfg.m_commands["test"] = "bazel test //...";
        cfg.m_commands["deps"] = "bazel mod tidy";

        AgentRole implementer{};
        implementer.m_name = "implementer";
        implementer.m_systemPrompt = "Implement requested changes cleanly while respecting static analysis rules.";
        implementer.m_readDirs = { "." };

        implementer.m_writeDirs = { "." };
        implementer.m_allowedCommands = { "build", "test" };
        cfg.m_roles["implementer"] = std::move(implementer);

        AgentRole reviewer{};
        reviewer.m_name = "reviewer";
        reviewer.m_systemPrompt = "Audit code changes for bugs, complexity, and architectural violations. Read-only.";
        reviewer.m_readDirs = { "." };

        reviewer.m_allowedCommands = { "test" };
        cfg.m_roles["reviewer"] = std::move(reviewer);

        return cfg;
    }

    AiConfig parseAiConfig(const std::string_view tomlText)
    {
        struct RawEntry
        {
            std::string m_section{};
            std::string m_key{};
            std::string m_val{};
        };

        AiConfig cfg{};
        std::string currentSection{};
        std::vector<RawEntry> entries{};

        size_t pos{ 0ULL };
        while(pos < tomlText.size())
        {
            const size_t nl{ tomlText.find('\n', pos) };
            std::string_view rawLine{
                (nl == std::string_view::npos) ? tomlText.substr(pos) : tomlText.substr(pos, nl - pos)
            };

            pos = (nl == std::string_view::npos) ? tomlText.size() : (nl + 1ULL);

            bool inQuotes{ false };
            for(size_t i{ 0ULL }; i < rawLine.size(); ++i)
            {
                if(rawLine[i] == '\\' && inQuotes && (i + 1ULL) < rawLine.size())
                { ++i; continue; }

                if(rawLine[i] == '"')
                { inQuotes = !inQuotes; continue; }

                if(rawLine[i] == '#' && !inQuotes)
                { rawLine = rawLine.substr(0ULL, i); break; }
            }

            const size_t eq{ rawLine.find('=') };
            std::array<std::string_view, 3> slices{
                rawLine,
                (eq != std::string_view::npos) ? rawLine.substr(0ULL, eq) : std::string_view{},
                (eq != std::string_view::npos) ? rawLine.substr(eq + 1ULL) : std::string_view{}
            };
            for (std::string_view& s : slices)
            {
                s = trimConfigLine(s);
            }

            if(slices[0].empty()) continue;

            if(slices[0].front() == '[' && slices[0].back() == ']')
            {
                std::string_view sec{ slices[0].substr(1ULL, slices[0].size() - 2ULL) };
                while(!sec.empty() && (sec.front() == ' ' || sec.front() == '\t')) sec.remove_prefix(1ULL);
                while(!sec.empty() && (sec.back() == ' ' || sec.back() == '\t')) sec.remove_suffix(1ULL);
                currentSection.assign(sec.data(), sec.size());

                if(currentSection.starts_with("ai.roles.") && currentSection.size() > 9ULL)
                {
                    const std::string roleName{ currentSection.substr(9ULL) };
                    cfg.m_roles[roleName].m_name = roleName;
                }

                continue;
            }

            if(eq != std::string_view::npos && !slices[1].empty())
            {
                entries.push_back(RawEntry{ currentSection, std::string{ slices[1] }, std::string{ slices[2] } });
            }
        }

        struct BoolSlot
        { std::string_view m_sec; std::string_view m_key; bool* m_dst; };
        const std::array<BoolSlot, 10> boolSlots{{
            { "ai.llm",                "prefix_caching",     &cfg.m_llm.m_prefixCaching },
            { "ai.context",            "enabled",            &cfg.m_context.m_enabled },
            { "ai.context",            "ast",                &cfg.m_context.m_includeAst },
            { "ai.context",            "code_complexity",    &cfg.m_context.m_includeCodeComplexity },
            { "ai.context",            "duplicate_code",     &cfg.m_context.m_includeDuplicateCode },
            { "ai.context",            "function_depth",     &cfg.m_context.m_includeFunctionDepth },
            { "ai.context.violations", "directed_diamond",   &cfg.m_context.m_violationDirectedDiamond },
            { "ai.context.violations", "duplicate_call",     &cfg.m_context.m_violationDuplicateCall },
            { "ai.context.violations", "pure_linear_chain",  &cfg.m_context.m_violationPureLinearChain },
            { "ai.context.violations", "short_function",     &cfg.m_context.m_violationShortFunction },
        }};

        struct U32Slot
        { std::string_view m_key; uint32_t* m_dst; };
        const std::array<U32Slot, 6> u32Slots{{
            { "max_context_tokens", &cfg.m_llm.m_maxContextTokens },
            { "max_output_tokens",  &cfg.m_llm.m_maxOutputTokens },
            { "kv_cache_memory_mb", &cfg.m_llm.m_kvCacheMemoryMb },
            { "threads",            &cfg.m_llm.m_threads },
            { "fim_window_bytes",   &cfg.m_llm.m_fimWindowBytes },
            { "fim_max_tokens",     &cfg.m_llm.m_fimMaxTokens },
        }};

        for (const RawEntry& e : entries)
        {
            for (const BoolSlot& bs : boolSlots)
            {
                if(e.m_section == bs.m_sec && e.m_key == bs.m_key)
                {
                    *bs.m_dst = parseTomlBoolValue(e.m_val, *bs.m_dst);
                }
            }

            if(e.m_section == "ai.llm")
            {
                for (const U32Slot& us : u32Slots)
                {
                    if(e.m_key == us.m_key)
                    {
                        *us.m_dst = parseTomlU32Value(e.m_val, *us.m_dst);
                    }
                }
                if(e.m_key == "gpu_layers")
                {
                    cfg.m_llm.m_gpuLayers = parseTomlI32Value(e.m_val, cfg.m_llm.m_gpuLayers);
                }
                else if(e.m_key == "temperature")
                {
                    cfg.m_llm.m_temperature = parseTomlFloatValue(e.m_val, cfg.m_llm.m_temperature);
                }
            }

            std::string* strTarget{ nullptr };
            std::vector<std::string>* arrTarget{ nullptr };

            if(e.m_section == "ai" && e.m_key == "base_system_prompt") strTarget = &cfg.m_baseSystemPrompt;
            else if(e.m_section == "ai.llm" && e.m_key == "model_path") strTarget = &cfg.m_llm.m_modelPath;
            else if(e.m_section == "ai.llm" && e.m_key == "kv_cache_dtype") strTarget = &cfg.m_llm.m_kvCacheDtype;
            else if(e.m_section == "ai.llm" && e.m_key == "offload_config") strTarget = &cfg.m_llm.m_offloadConfigJson;
            else if(e.m_section == "ai.commands") strTarget = &cfg.m_commands[e.m_key];
            else if(e.m_section.starts_with("ai.roles.") && e.m_section.size() > 9ULL)
            {
                AgentRole& role{ cfg.m_roles[e.m_section.substr(9ULL)] };
                if(e.m_key == "system_prompt") strTarget = &role.m_systemPrompt;
                else if(e.m_key == "read_dirs") arrTarget = &role.m_readDirs;
                else if(e.m_key == "write_dirs") arrTarget = &role.m_writeDirs;
                else if(e.m_key == "deny_dirs") arrTarget = &role.m_denyDirs;
                else if(e.m_key == "allowed_commands") arrTarget = &role.m_allowedCommands;
            }

            if(strTarget != nullptr) *strTarget = unescapeTomlString(e.m_val);

            if(arrTarget != nullptr) *arrTarget = parseTomlStringArray(e.m_val);
        }

        return cfg;
    }

    std::string serializeAiConfig(const AiConfig& config)
    {
        struct TomlLine
        {
            std::string m_header{};
            std::string m_key{};
            std::string m_rawLiteral{};
            std::string_view m_escapedString{};

            bool m_isQuotedString{ false };
            const std::vector<std::string>* m_arrayPtr{ nullptr };
        };

        std::vector<TomlLine> lines{};
        lines.reserve(48ULL);

        lines.push_back(TomlLine{ "[ai]", "base_system_prompt", {}, config.m_baseSystemPrompt, true, nullptr });
        lines.push_back(TomlLine{ "[ai.llm]", "model_path", {}, config.m_llm.m_modelPath, true, nullptr });
        lines.push_back(TomlLine{ {}, "max_context_tokens", std::to_string(config.m_llm.m_maxContextTokens), {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "max_output_tokens", std::to_string(config.m_llm.m_maxOutputTokens), {}, false, nullptr });

        lines.push_back(TomlLine{ {}, "kv_cache_memory_mb", std::to_string(config.m_llm.m_kvCacheMemoryMb), {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "kv_cache_dtype", {}, config.m_llm.m_kvCacheDtype, true, nullptr });
        lines.push_back(TomlLine{ {}, "offload_config", {}, config.m_llm.m_offloadConfigJson, true, nullptr });
        lines.push_back(TomlLine{ {}, "threads", std::to_string(config.m_llm.m_threads), {}, false, nullptr });

        lines.push_back(TomlLine{ {}, "gpu_layers", std::to_string(config.m_llm.m_gpuLayers), {}, false, nullptr });

        std::ostringstream tempSs{};
        tempSs << config.m_llm.m_temperature;
        lines.push_back(TomlLine{ {}, "temperature", tempSs.str(), {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "prefix_caching", config.m_llm.m_prefixCaching ? "true" : "false", {}, false, nullptr });

        lines.push_back(TomlLine{ {}, "fim_window_bytes", std::to_string(config.m_llm.m_fimWindowBytes), {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "fim_max_tokens", std::to_string(config.m_llm.m_fimMaxTokens), {}, false, nullptr });

        lines.push_back(TomlLine{ "[ai.context]", "enabled", config.m_context.m_enabled ? "true" : "false", {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "ast", config.m_context.m_includeAst ? "true" : "false", {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "code_complexity", config.m_context.m_includeCodeComplexity ? "true" : "false", {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "duplicate_code", config.m_context.m_includeDuplicateCode ? "true" : "false", {}, false, nullptr });

        lines.push_back(TomlLine{ {}, "function_depth", config.m_context.m_includeFunctionDepth ? "true" : "false", {}, false, nullptr });

        lines.push_back(TomlLine{ "[ai.context.violations]", "directed_diamond", config.m_context.m_violationDirectedDiamond ? "true" : "false", {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "duplicate_call", config.m_context.m_violationDuplicateCall ? "true" : "false", {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "pure_linear_chain", config.m_context.m_violationPureLinearChain ? "true" : "false", {}, false, nullptr });
        lines.push_back(TomlLine{ {}, "short_function", config.m_context.m_violationShortFunction ? "true" : "false", {}, false, nullptr });

        bool firstCmd{ true };
        for (const auto& [cmdKey, cmdVal] : config.m_commands)
        {
            lines.push_back(TomlLine{ firstCmd ? "[ai.commands]" : "", cmdKey, {}, cmdVal, true, nullptr });
            firstCmd = false;
        }
        if(firstCmd)
        {
            lines.push_back(TomlLine{ "[ai.commands]", {}, {}, {}, false, nullptr });
        }

        for (const auto& [roleName, role] : config.m_roles)
        {
            std::string hdr{ "[ai.roles." + roleName + "]" };
            if(!role.m_systemPrompt.empty())
            {
                lines.push_back(TomlLine{ std::move(hdr), "system_prompt", {}, role.m_systemPrompt, true, nullptr });
                hdr.clear();
            }

            if(!role.m_readDirs.empty())
            {
                lines.push_back(TomlLine{ std::move(hdr), "read_dirs", {}, {}, false, &role.m_readDirs });
                hdr.clear();
            }

            if(!role.m_writeDirs.empty())
            {
                lines.push_back(TomlLine{ std::move(hdr), "write_dirs", {}, {}, false, &role.m_writeDirs });
                hdr.clear();
            }

            if(!role.m_denyDirs.empty())
            {
                lines.push_back(TomlLine{ std::move(hdr), "deny_dirs", {}, {}, false, &role.m_denyDirs });
                hdr.clear();
            }

            if(!role.m_allowedCommands.empty())
            {
                lines.push_back(TomlLine{ std::move(hdr), "allowed_commands", {}, {}, false, &role.m_allowedCommands });
                hdr.clear();
            }

            if(!hdr.empty())
            {
                lines.push_back(TomlLine{ std::move(hdr), {}, {}, {}, false, nullptr });
            }
        }

        std::ostringstream out{};
        bool anyEmitted{ false };
        for (const TomlLine& ln : lines)
        {
            if(!ln.m_header.empty())
            {
                if(anyEmitted) out << "\n";

                out << ln.m_header << "\n";
                anyEmitted = true;
            }

            if(ln.m_key.empty()) continue;

            out << ln.m_key << " = ";
            if(ln.m_isQuotedString)
            {
                out << "\"" << escapeTomlString(ln.m_escapedString) << "\"\n";
            }
            else if(ln.m_arrayPtr != nullptr)
            {
                out << formatTomlStringArray(*ln.m_arrayPtr) << "\n";
            }
            else
            {
                out << ln.m_rawLiteral << "\n";
            }
        }
        return out.str();
    }

    bool writeSerializedAiConfigFile(const std::filesystem::path& configFilePath, const std::string_view serializedToml)
    {
        std::error_code ec{};
        if(configFilePath.has_parent_path())
        {
            std::filesystem::create_directories(configFilePath.parent_path(), ec);
            if(ec) return false;
        }

        std::ofstream out{ configFilePath, std::ios::binary | std::ios::trunc };
        if(!out.is_open()) return false;

        if(!serializedToml.empty())
        {
            out.write(serializedToml.data(), static_cast<std::streamsize>(serializedToml.size()));
        }

        out.flush();
        return out.good();
    }

    AiConfig loadOrCreateAiConfig(const std::filesystem::path& workspaceRoot)
    {
        const std::filesystem::path cfgPath{ resolveAiConfigPath(workspaceRoot) };
        std::error_code ec{};
        if(std::filesystem::is_regular_file(cfgPath, ec) && !ec)
        {
            std::ifstream in{ cfgPath, std::ios::binary };
            if(in.is_open())
            {
                std::ostringstream ss{};
                ss << in.rdbuf();
                return parseAiConfig(ss.str());
            }
        }

        const AiConfig defaults{ makeDefaultAiConfig() };
        const std::string serialized{ serializeAiConfig(defaults) };
        (void)writeSerializedAiConfigFile(cfgPath, serialized);
        return defaults;
    }

    bool saveAiConfig(const std::filesystem::path& workspaceRoot, const AiConfig& config)
    {
        const std::filesystem::path cfgPath{ resolveAiConfigPath(workspaceRoot) };
        const std::string serialized{ serializeAiConfig(config) };
        return writeSerializedAiConfigFile(cfgPath, serialized);
    }
}