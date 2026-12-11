#ifndef AI_AI_CONFIG_H
#define AI_AI_CONFIG_H

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "algorithms/metrics.h"

namespace rogue
{
    enum class PathPermission : uint8_t
    {
        Deny = 0,
        ReadOnly,
        ReadWrite
    };

    struct LlmEngineConfig
    {
        std::string m_modelPath{};
        uint32_t m_maxContextTokens{ 32768U };
        uint32_t m_maxOutputTokens{ 4096U };
        uint32_t m_kvCacheMemoryMb{ 2048U };     // 2.0 GiB default (fits 32k context)








        std::string m_kvCacheDtype{ "auto" };    // "auto", "bfloat16", "fp8", "fp8_e4m3"
        std::string m_offloadConfigJson{};       // Optional llm_model_params.offload_config JSON


        uint32_t m_fimWindowBytes{ 4096U };
        uint32_t m_fimMaxTokens{ 256U };
        uint32_t m_threads{ 0U };

        int32_t m_gpuLayers{ -1 };
        float m_temperature{ 0.2f };
        bool m_prefixCaching{ true };
    };

    // Opt-in by default; explicit opt-out in .spectre/ai.toml
    struct AiContextConfig
    {
        bool m_enabled{ true };
        bool m_includeAst{ true };
        bool m_includeCodeComplexity{ true };
        bool m_includeDuplicateCode{ true };

        bool m_includeFunctionDepth{ true };

        bool m_violationDirectedDiamond{ true };
        bool m_violationDuplicateCall{ true };
        bool m_violationPureLinearChain{ true };
        bool m_violationShortFunction{ true };

        [[nodiscard]] bool isViolationEnabled(ViolationKind kind) const noexcept;
    };

    struct AgentRole
    {
        std::string m_name{};
        std::string m_systemPrompt{};
        std::vector<std::string> m_readDirs{};
        std::vector<std::string> m_writeDirs{};

        std::vector<std::string> m_denyDirs{};
        std::vector<std::string> m_allowedCommands{};
    };

    struct AiConfig
    {
        LlmEngineConfig m_llm{};
        AiContextConfig m_context{};
        std::string m_baseSystemPrompt{
            "You are Spectre's integrated coding agent. Follow repository style and static analysis constraints."
        };

        std::map<std::string, std::string> m_commands{};
        std::map<std::string, AgentRole> m_roles{};

        [[nodiscard]] const AgentRole* findRole(std::string_view roleName) const noexcept;
        [[nodiscard]] std::optional<std::string> resolveCommand(const AgentRole& role, std::string_view commandKey) const;
    };

    // --- Path Normalization & Longest-Prefix ACL Resolution ---
    [[nodiscard]] std::optional<std::string> normalizeWorkspaceRelativePath(std::string_view rawPath, std::string_view workspaceRoot = ".");

    [[nodiscard]] bool pathMatchesRulePrefix(std::string_view normalizedTarget, std::string_view normalizedRule) noexcept;

    [[nodiscard]] PathPermission resolvePathPermission(
        const AgentRole& role,
        std::string_view targetPath,
        std::string_view workspaceRoot = ".");

    [[nodiscard]] bool canRoleReadPath(
        const AgentRole& role,
        std::string_view targetPath,
        std::string_view workspaceRoot = ".");

    [[nodiscard]] bool canRoleWritePath(
        const AgentRole& role,
        std::string_view targetPath,
        std::string_view workspaceRoot = ".");

    [[nodiscard]] bool isCommandAllowedForRole(const AgentRole& role, std::string_view commandKey) noexcept;

    // --- TOML Serialization / Parsing Helpers ---
    [[nodiscard]] std::string_view trimConfigLine(std::string_view sv) noexcept;
    [[nodiscard]] std::string escapeTomlString(std::string_view raw);
    [[nodiscard]] std::string unescapeTomlString(std::string_view raw);

    [[nodiscard]] std::vector<std::string> parseTomlStringArray(std::string_view raw);
    [[nodiscard]] std::string formatTomlStringArray(const std::vector<std::string>& items);

    // --- Config Lifecycle (.spectre/ai.toml) ---
    [[nodiscard]] std::filesystem::path resolveAiConfigPath(const std::filesystem::path& workspaceRoot);
    [[nodiscard]] AiConfig makeDefaultAiConfig();
    [[nodiscard]] AiConfig parseAiConfig(std::string_view tomlText);

    [[nodiscard]] std::string serializeAiConfig(const AiConfig& config);
    [[nodiscard]] AiConfig loadOrCreateAiConfig(const std::filesystem::path& workspaceRoot);
    [[nodiscard]] bool saveAiConfig(const std::filesystem::path& workspaceRoot, const AiConfig& config);
}

#endif // AI_AI_CONFIG_H