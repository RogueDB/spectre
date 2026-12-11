#include "ai/ai_config.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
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
        // Empty normalizedRule represents workspace root "."
        if(normalizedRule.empty()) return true;

        if(normalizedTarget == normalizedRule) return true;

        return normalizedTarget.size() > normalizedRule.size() &&
               normalizedTarget.starts_with(normalizedRule) &&
               normalizedTarget[normalizedRule.size()] == '/';
    }

    PathPermission resolvePathPermission(
        const AgentRole& role,
        const std::string_view targetPath,
        const std::string_view workspaceRoot)
    {
        const std::optional<std::string> normTarget{ normalizeWorkspaceRelativePath(targetPath, workspaceRoot) };
        if(!normTarget.has_value()) return PathPermission::Deny;

        bool matched{ false };
        size_t bestLen{ 0ULL };
        PathPermission bestPerm{ PathPermission::Deny };

        auto evaluateList = [&](const std::vector<std::string>& rules, const PathPermission perm)
        {
            for (const std::string& rawRule : rules)
            {
                const std::optional<std::string> normRule{ normalizeWorkspaceRelativePath(rawRule, workspaceRoot) };
                if(!normRule.has_value()) continue;

                if(!pathMatchesRulePrefix(*normTarget, *normRule)) continue;

                const size_t ruleLen{ normRule->size() };
                if(!matched || ruleLen > bestLen)
                {
                    matched = true;
                    bestLen = ruleLen;
                    bestPerm = perm;
                }
                else if(ruleLen == bestLen)
                {
                    // Most restrictive permission wins on equal-length tie
                    if(static_cast<uint8_t>(perm) < static_cast<uint8_t>(bestPerm))
                    {
                        bestPerm = perm;
                    }
                }
            }
        };

        // Evaluate all three lists so longest prefix always wins (e.g. foo/tests ReadOnly overrides foo ReadWrite)
        evaluateList(role.m_writeDirs, PathPermission::ReadWrite);
        evaluateList(role.m_readDirs, PathPermission::ReadOnly);
        evaluateList(role.m_denyDirs, PathPermission::Deny);

        if(!matched)
        {
            // If a role specifies no directory rules at all, default to read-only within workspace
            if(role.m_readDirs.empty() && role.m_writeDirs.empty() && role.m_denyDirs.empty())
            {
                return PathPermission::ReadOnly;
            }

            return PathPermission::Deny;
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

    std::string unescapeTomlString(std::string_view raw)
    {
        raw = trimConfigLine(raw);
        if(raw.size() >= 2ULL && raw.front() == '"' && raw.back() == '"')
        {
            raw.remove_prefix(1ULL);
            raw.remove_suffix(1ULL);
        }

        std::string out{};
        out.reserve(raw.size());
        for(size_t i{ 0ULL }; i < raw.size(); ++i)
        {
            if(raw[i] == '\\' && (i + 1ULL) < raw.size())
            {
                ++i;
                switch(raw[i])
                {
                case '\\': out.push_back('\\'); break;
                case '"':  out.push_back('"');  break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;

                case 't':  out.push_back('\t'); break;
                default:   out.push_back(raw[i]); break;
                }
            }
            else
            {
                out.push_back(raw[i]);
            }
        }
        return out;
    }

    std::vector<std::string> parseTomlStringArray(std::string_view raw)
    {
        std::vector<std::string> items{};
        raw = trimConfigLine(raw);
        if(raw.size() < 2ULL || raw.front() != '[' || raw.back() != ']') return items;

        raw.remove_prefix(1ULL);
        raw.remove_suffix(1ULL);

        size_t pos{ 0ULL };
        while(pos < raw.size())
        {
            while(pos < raw.size() && (raw[pos] == ' ' || raw[pos] == '\t' || raw[pos] == ',')) ++pos;
            if(pos >= raw.size()) break;

            if(raw[pos] == '"')
            {
                const size_t start{ pos };
                ++pos;
                while(pos < raw.size())
                {
                    if(raw[pos] == '\\' && (pos + 1ULL) < raw.size())
                    {
                        pos += 2ULL;
                        continue;
                    }

                    if(raw[pos] == '"')
                    {
                        ++pos;
                        break;
                    }

                    ++pos;
                }
                items.push_back(unescapeTomlString(raw.substr(start, pos - start)));
            }
            else
            {
                const size_t comma{ raw.find(',', pos) };
                const std::string_view token{
                    trimConfigLine(comma == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, comma - pos))
                };

                if(!token.empty()) items.emplace_back(token);

                if(comma == std::string_view::npos) break;

                pos = comma + 1ULL;
            }
        }
        return items;
    }

    std::string formatTomlStringArray(const std::vector<std::string>& items)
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
        AiConfig cfg{};
        std::string section{};

        auto parseBool = [](std::string_view v, const bool fallback) noexcept -> bool
        {
            v = trimConfigLine(v);
            if(v == "true") return true;

            if(v == "false") return false;

            return fallback;
        };

        auto parseU32 = [](std::string_view v, const uint32_t fallback) noexcept -> uint32_t
        {
            v = trimConfigLine(v);
            uint32_t out{ fallback };
            const auto res{ std::from_chars(v.data(), v.data() + v.size(), out) };
            return (res.ec == std::errc{}) ? out : fallback;
        };

        auto parseI32 = [](std::string_view v, const int32_t fallback) noexcept -> int32_t
        {
            v = trimConfigLine(v);
            int32_t out{ fallback };
            const auto res{ std::from_chars(v.data(), v.data() + v.size(), out) };
            return (res.ec == std::errc{}) ? out : fallback;
        };

        auto parseFloat = [](std::string_view v, const float fallback) noexcept -> float
        {
            const std::string s{ trimConfigLine(v) };
            if(s.empty()) return fallback;

            char* endPtr{ nullptr };
            const float val{ std::strtof(s.c_str(), &endPtr) };
            return (endPtr && endPtr != s.c_str()) ? val : fallback;
        };

        size_t pos{ 0ULL };
        while(pos < tomlText.size())
        {
            const size_t nl{ tomlText.find('\n', pos) };
            std::string_view line{
                (nl == std::string_view::npos) ? tomlText.substr(pos) : tomlText.substr(pos, nl - pos)
            };

            pos = (nl == std::string_view::npos) ? tomlText.size() : (nl + 1ULL);

            // Strip inline comments outside quotes
            bool inQuotes{ false };
            for(size_t i{ 0ULL }; i < line.size(); ++i)
            {
                if(line[i] == '\\' && inQuotes && (i + 1ULL) < line.size())
                { ++i; continue; }

                if(line[i] == '"')
                { inQuotes = !inQuotes; continue; }

                if(line[i] == '#' && !inQuotes)
                { line = line.substr(0ULL, i); break; }
            }

            line = trimConfigLine(line);
            if(line.empty()) continue;

            if(line.front() == '[' && line.back() == ']')
            {
                section = std::string{ trimConfigLine(line.substr(1ULL, line.size() - 2ULL)) };
                if(section.starts_with("ai.roles.") && section.size() > 9ULL)
                {
                    const std::string roleName{ section.substr(9ULL) };
                    cfg.m_roles[roleName].m_name = roleName;
                }

                continue;
            }

            const size_t eq{ line.find('=') };
            if(eq == std::string_view::npos) continue;

            const std::string_view key{ trimConfigLine(line.substr(0ULL, eq)) };
            const std::string_view val{ trimConfigLine(line.substr(eq + 1ULL)) };

            if(section == "ai")
            {
                if(key == "base_system_prompt") cfg.m_baseSystemPrompt = unescapeTomlString(val);
            }
            else if(section == "ai.llm")
            {
                if(key == "model_path") cfg.m_llm.m_modelPath = unescapeTomlString(val);
                else if(key == "max_context_tokens") cfg.m_llm.m_maxContextTokens = parseU32(val, cfg.m_llm.m_maxContextTokens);
                else if(key == "max_output_tokens") cfg.m_llm.m_maxOutputTokens = parseU32(val, cfg.m_llm.m_maxOutputTokens);
                else if(key == "kv_cache_memory_mb") cfg.m_llm.m_kvCacheMemoryMb = parseU32(val, cfg.m_llm.m_kvCacheMemoryMb);
                else if(key == "kv_cache_dtype") cfg.m_llm.m_kvCacheDtype = unescapeTomlString(val);
                else if(key == "offload_config") cfg.m_llm.m_offloadConfigJson = unescapeTomlString(val);
                else if(key == "threads") cfg.m_llm.m_threads = parseU32(val, cfg.m_llm.m_threads);
                else if(key == "gpu_layers") cfg.m_llm.m_gpuLayers = parseI32(val, cfg.m_llm.m_gpuLayers);
                else if(key == "temperature") cfg.m_llm.m_temperature = parseFloat(val, cfg.m_llm.m_temperature);
                else if(key == "prefix_caching") cfg.m_llm.m_prefixCaching = parseBool(val, cfg.m_llm.m_prefixCaching);
                else if(key == "fim_window_bytes") cfg.m_llm.m_fimWindowBytes = parseU32(val, cfg.m_llm.m_fimWindowBytes);
                else if(key == "fim_max_tokens") cfg.m_llm.m_fimMaxTokens = parseU32(val, cfg.m_llm.m_fimMaxTokens);
            }
            else if(section == "ai.context")
            {
                if(key == "enabled") cfg.m_context.m_enabled = parseBool(val, cfg.m_context.m_enabled);
                else if(key == "ast") cfg.m_context.m_includeAst = parseBool(val, cfg.m_context.m_includeAst);
                else if(key == "code_complexity") cfg.m_context.m_includeCodeComplexity = parseBool(val, cfg.m_context.m_includeCodeComplexity);
                else if(key == "duplicate_code") cfg.m_context.m_includeDuplicateCode = parseBool(val, cfg.m_context.m_includeDuplicateCode);
                else if(key == "function_depth") cfg.m_context.m_includeFunctionDepth = parseBool(val, cfg.m_context.m_includeFunctionDepth);
            }
            else if(section == "ai.context.violations")
            {
                if(key == "directed_diamond") cfg.m_context.m_violationDirectedDiamond = parseBool(val, cfg.m_context.m_violationDirectedDiamond);
                else if(key == "duplicate_call") cfg.m_context.m_violationDuplicateCall = parseBool(val, cfg.m_context.m_violationDuplicateCall);
                else if(key == "pure_linear_chain") cfg.m_context.m_violationPureLinearChain = parseBool(val, cfg.m_context.m_violationPureLinearChain);
                else if(key == "short_function") cfg.m_context.m_violationShortFunction = parseBool(val, cfg.m_context.m_violationShortFunction);
            }
            else if(section == "ai.commands")
            {
                if(!key.empty()) cfg.m_commands[std::string{ key }] = unescapeTomlString(val);
            }
            else if(section.starts_with("ai.roles.") && section.size() > 9ULL)
            {
                const std::string roleName{ section.substr(9ULL) };
                AgentRole& role{ cfg.m_roles[roleName] };
                role.m_name = roleName;

                if(key == "system_prompt") role.m_systemPrompt = unescapeTomlString(val);
                else if(key == "read_dirs") role.m_readDirs = parseTomlStringArray(val);
                else if(key == "write_dirs") role.m_writeDirs = parseTomlStringArray(val);
                else if(key == "deny_dirs") role.m_denyDirs = parseTomlStringArray(val);
                else if(key == "allowed_commands") role.m_allowedCommands = parseTomlStringArray(val);
            }
        }

        return cfg;
    }

    std::string serializeAiConfig(const AiConfig& config)
    {
        auto boolStr = [](const bool b) noexcept -> const char*
        { return b ? "true" : "false"; };

        std::ostringstream out{};
        out << "[ai]\n";
        out << "base_system_prompt = \"" << escapeTomlString(config.m_baseSystemPrompt) << "\"\n\n";

        out << "[ai.llm]\n";
        out << "model_path = \"" << escapeTomlString(config.m_llm.m_modelPath) << "\"\n";
        out << "max_context_tokens = " << config.m_llm.m_maxContextTokens << "\n";
        out << "max_output_tokens = " << config.m_llm.m_maxOutputTokens << "\n";

        out << "kv_cache_memory_mb = " << config.m_llm.m_kvCacheMemoryMb << "\n";
        out << "kv_cache_dtype = \"" << escapeTomlString(config.m_llm.m_kvCacheDtype) << "\"\n";
        out << "offload_config = \"" << escapeTomlString(config.m_llm.m_offloadConfigJson) << "\"\n";
        out << "threads = " << config.m_llm.m_threads << "\n";

        out << "gpu_layers = " << config.m_llm.m_gpuLayers << "\n";
        out << "temperature = " << config.m_llm.m_temperature << "\n";
        out << "prefix_caching = " << boolStr(config.m_llm.m_prefixCaching) << "\n";
        out << "fim_window_bytes = " << config.m_llm.m_fimWindowBytes << "\n";

        out << "fim_max_tokens = " << config.m_llm.m_fimMaxTokens << "\n\n";

        out << "[ai.context]\n";
        out << "enabled = " << boolStr(config.m_context.m_enabled) << "\n";
        out << "ast = " << boolStr(config.m_context.m_includeAst) << "\n";
        out << "code_complexity = " << boolStr(config.m_context.m_includeCodeComplexity) << "\n";

        out << "duplicate_code = " << boolStr(config.m_context.m_includeDuplicateCode) << "\n";
        out << "function_depth = " << boolStr(config.m_context.m_includeFunctionDepth) << "\n\n";

        out << "[ai.context.violations]\n";
        out << "directed_diamond = " << boolStr(config.m_context.m_violationDirectedDiamond) << "\n";
        out << "duplicate_call = " << boolStr(config.m_context.m_violationDuplicateCall) << "\n";
        out << "pure_linear_chain = " << boolStr(config.m_context.m_violationPureLinearChain) << "\n";

        out << "short_function = " << boolStr(config.m_context.m_violationShortFunction) << "\n\n";

        out << "[ai.commands]\n";
        for (const auto& [cmdKey, cmdVal] : config.m_commands)
        {
            out << cmdKey << " = \"" << escapeTomlString(cmdVal) << "\"\n";
        }

        out << "\n";

        for (const auto& [roleName, role] : config.m_roles)
        {
            out << "[ai.roles." << roleName << "]\n";
            if(!role.m_systemPrompt.empty())
            {
                out << "system_prompt = \"" << escapeTomlString(role.m_systemPrompt) << "\"\n";
            }

            if(!role.m_readDirs.empty())
            {
                out << "read_dirs = " << formatTomlStringArray(role.m_readDirs) << "\n";
            }

            if(!role.m_writeDirs.empty())
            {
                out << "write_dirs = " << formatTomlStringArray(role.m_writeDirs) << "\n";
            }

            if(!role.m_denyDirs.empty())
            {
                out << "deny_dirs = " << formatTomlStringArray(role.m_denyDirs) << "\n";
            }

            if(!role.m_allowedCommands.empty())
            {
                out << "allowed_commands = " << formatTomlStringArray(role.m_allowedCommands) << "\n";
            }

            out << "\n";
        }

        return out.str();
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
        (void)saveAiConfig(workspaceRoot, defaults);
        return defaults;
    }

    bool saveAiConfig(const std::filesystem::path& workspaceRoot, const AiConfig& config)
    {
        const std::filesystem::path cfgPath{ resolveAiConfigPath(workspaceRoot) };
        std::error_code ec{};
        if(cfgPath.has_parent_path())
        {
            std::filesystem::create_directories(cfgPath.parent_path(), ec);
            if(ec) return false;
        }

        std::ofstream out{ cfgPath, std::ios::binary | std::ios::trunc };
        if(!out.is_open()) return false;

        const std::string text{ serializeAiConfig(config) };
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        return out.good();
    }
}