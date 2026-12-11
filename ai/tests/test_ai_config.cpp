#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "ai/ai_config.h"

namespace rogue
{
    class AiConfigTest : public ::testing::Test
    {
    protected:
        std::filesystem::path m_tempDir{};

        void SetUp() override
        {
            const auto stamp{ std::chrono::steady_clock::now().time_since_epoch().count() };
            m_tempDir = std::filesystem::temp_directory_path() /
                        ("spectre_ai_config_test_" + std::to_string(stamp));
            std::error_code ec{};
            std::filesystem::remove_all(m_tempDir, ec);
            std::filesystem::create_directories(m_tempDir, ec);
        }

        void TearDown() override
        {
            if (!m_tempDir.empty())
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_tempDir, ec);
            }
        }
    };

    // =========================================================================
    // 1. Violation Opt-Out Flags & Role Command Lookup
    // =========================================================================

    TEST_F(AiConfigTest, AiContextConfig_IsViolationEnabledAllBranches)
    {
        AiContextConfig cfg{};
        EXPECT_TRUE(cfg.isViolationEnabled(ViolationKind::DirectedDiamond));
        EXPECT_TRUE(cfg.isViolationEnabled(ViolationKind::DuplicateCall));
        EXPECT_TRUE(cfg.isViolationEnabled(ViolationKind::PureLinearChain));
        EXPECT_TRUE(cfg.isViolationEnabled(ViolationKind::ShortFunction));
        EXPECT_FALSE(cfg.isViolationEnabled(static_cast<ViolationKind>(255)));

        // Opt-out individual violations
        cfg.m_violationDirectedDiamond = false;
        cfg.m_violationShortFunction = false;
        EXPECT_FALSE(cfg.isViolationEnabled(ViolationKind::DirectedDiamond));
        EXPECT_TRUE(cfg.isViolationEnabled(ViolationKind::DuplicateCall));
        EXPECT_TRUE(cfg.isViolationEnabled(ViolationKind::PureLinearChain));
        EXPECT_FALSE(cfg.isViolationEnabled(ViolationKind::ShortFunction));

        // Master switch disables all violations even when individual flags are true
        cfg.m_enabled = false;
        EXPECT_FALSE(cfg.isViolationEnabled(ViolationKind::DuplicateCall));
        EXPECT_FALSE(cfg.isViolationEnabled(ViolationKind::PureLinearChain));
    }

    TEST_F(AiConfigTest, AiConfig_FindRoleAndResolveCommand)
    {
        AiConfig cfg{};
        EXPECT_EQ(cfg.findRole(""), nullptr);
        EXPECT_EQ(cfg.findRole("nonexistent"), nullptr);

        cfg.m_commands["build"] = "bazel build //...";
        cfg.m_commands["empty_cmd"] = "";

        AgentRole role{};
        role.m_name = "builder";
        role.m_allowedCommands = { "build", "missing_def", "empty_cmd" };
        cfg.m_roles["builder"] = role;

        const AgentRole* found{ cfg.findRole("builder") };
        ASSERT_NE(found, nullptr);
        EXPECT_EQ(found->m_name, "builder");

        // Valid allowed & defined command
        const auto buildCmd{ cfg.resolveCommand(*found, "build") };
        ASSERT_TRUE(buildCmd.has_value());
        EXPECT_EQ(*buildCmd, "bazel build //...");

        // Disallowed, undefined, empty-definition, and empty-key branches
        EXPECT_FALSE(cfg.resolveCommand(*found, "test").has_value());
        EXPECT_FALSE(cfg.resolveCommand(*found, "missing_def").has_value());
        EXPECT_FALSE(cfg.resolveCommand(*found, "empty_cmd").has_value());
        EXPECT_FALSE(cfg.resolveCommand(*found, "").has_value());
    }

    // =========================================================================
    // 2. Path Normalization & Longest-Prefix ACL Resolution
    // =========================================================================

    TEST_F(AiConfigTest, NormalizeWorkspaceRelativePath_ValidInvalidAndTraversal)
    {
        // Root representations
        EXPECT_EQ(normalizeWorkspaceRelativePath(""), std::optional<std::string>{ "" });
        EXPECT_EQ(normalizeWorkspaceRelativePath("   \t\n "), std::optional<std::string>{ "" });
        EXPECT_EQ(normalizeWorkspaceRelativePath("."), std::optional<std::string>{ "" });
        EXPECT_EQ(normalizeWorkspaceRelativePath("./"), std::optional<std::string>{ "" });
        EXPECT_EQ(normalizeWorkspaceRelativePath("./."), std::optional<std::string>{ "" });

        // Relative normalization, slashes, and internal dot segments
        EXPECT_EQ(normalizeWorkspaceRelativePath("./foo/bar/"), std::optional<std::string>{ "foo/bar" });
        EXPECT_EQ(normalizeWorkspaceRelativePath("foo\\tests\\test_a.cpp"), std::optional<std::string>{ "foo/tests/test_a.cpp" });
        EXPECT_EQ(normalizeWorkspaceRelativePath("foo/./sub/../bar.cpp"), std::optional<std::string>{ "foo/bar.cpp" });

        // Traversal outside workspace root -> std::nullopt
        EXPECT_FALSE(normalizeWorkspaceRelativePath("..").has_value());
        EXPECT_FALSE(normalizeWorkspaceRelativePath("../outside.cpp").has_value());
        EXPECT_FALSE(normalizeWorkspaceRelativePath("foo/../../outside.cpp").has_value());

        // Absolute paths inside vs outside workspace root
        const std::filesystem::path absInside{ m_tempDir / "foo" / "main.cpp" };
        EXPECT_EQ(
            normalizeWorkspaceRelativePath(absInside.string(), m_tempDir.string()),
            std::optional<std::string>{ "foo/main.cpp" });

        const std::filesystem::path absOutside{ m_tempDir.parent_path() / "escape.cpp" };
        EXPECT_FALSE(normalizeWorkspaceRelativePath(absOutside.string(), m_tempDir.string()).has_value());
    }

    TEST_F(AiConfigTest, PathMatchesRulePrefix_Boundaries)
    {
        // Empty rule matches root and every normalized descendant
        EXPECT_TRUE(pathMatchesRulePrefix("", ""));
        EXPECT_TRUE(pathMatchesRulePrefix("foo/bar.cpp", ""));

        // Exact match & directory child match
        EXPECT_TRUE(pathMatchesRulePrefix("foo", "foo"));
        EXPECT_TRUE(pathMatchesRulePrefix("foo/bar.cpp", "foo"));
        EXPECT_TRUE(pathMatchesRulePrefix("foo/tests/a.cpp", "foo/tests"));

        // Partial prefix without '/' separator must NOT match
        EXPECT_FALSE(pathMatchesRulePrefix("foobar/baz.cpp", "foo"));
        EXPECT_FALSE(pathMatchesRulePrefix("foo_tests/a.cpp", "foo"));

        // Target shorter than rule must NOT match
        EXPECT_FALSE(pathMatchesRulePrefix("foo", "foo/tests"));
    }

    TEST_F(AiConfigTest, ResolvePathPermission_LongestPrefixAndTieBreakers)
    {
        // Empty role (no directory rules) -> defaults to ReadOnly for valid workspace paths, Deny for traversal
        {
            const AgentRole emptyRole{};
            EXPECT_EQ(resolvePathPermission(emptyRole, "src/main.cpp"), PathPermission::ReadOnly);
            EXPECT_EQ(resolvePathPermission(emptyRole, "../outside.cpp"), PathPermission::Deny);
            EXPECT_TRUE(canRoleReadPath(emptyRole, "src/main.cpp"));
            EXPECT_FALSE(canRoleWritePath(emptyRole, "src/main.cpp"));
        }

        // Write on foo/, ReadOnly override on foo/tests/
        {
            AgentRole role{};
            role.m_writeDirs = { "foo", "../invalid_rule_ignored" };
            role.m_readDirs = { "foo/tests" };

            EXPECT_EQ(resolvePathPermission(role, "foo/service.cpp"), PathPermission::ReadWrite);
            EXPECT_TRUE(canRoleReadPath(role, "foo/service.cpp"));
            EXPECT_TRUE(canRoleWritePath(role, "foo/service.cpp"));

            EXPECT_EQ(resolvePathPermission(role, "foo/tests"), PathPermission::ReadOnly);
            EXPECT_EQ(resolvePathPermission(role, "foo/tests/test_service.cpp"), PathPermission::ReadOnly);
            EXPECT_TRUE(canRoleReadPath(role, "foo/tests/test_service.cpp"));
            EXPECT_FALSE(canRoleWritePath(role, "foo/tests/test_service.cpp"));

            // Unmatched path outside foo/ -> Deny
            EXPECT_EQ(resolvePathPermission(role, "bar/other.cpp"), PathPermission::Deny);
            EXPECT_FALSE(canRoleReadPath(role, "bar/other.cpp"));
            EXPECT_FALSE(canRoleWritePath(role, "bar/other.cpp"));
        }

        // Deny override on nested secret directory + equal-length tie-breaking (most restrictive wins)
        {
            AgentRole role{};
            role.m_readDirs = { ".", "tie_dir" };
            role.m_writeDirs = { "src", "tie_dir" };
            role.m_denyDirs = { "src/secrets" };

            EXPECT_EQ(resolvePathPermission(role, "README.md"), PathPermission::ReadOnly);
            EXPECT_EQ(resolvePathPermission(role, "src/engine.cpp"), PathPermission::ReadWrite);
            EXPECT_EQ(resolvePathPermission(role, "src/secrets/token.txt"), PathPermission::Deny);

            // Equal length in write_dirs and read_dirs -> ReadOnly wins
            EXPECT_EQ(resolvePathPermission(role, "tie_dir/file.cpp"), PathPermission::ReadOnly);

            // Adding same path to deny_dirs -> Deny wins
            role.m_denyDirs.push_back("tie_dir");
            EXPECT_EQ(resolvePathPermission(role, "tie_dir/file.cpp"), PathPermission::Deny);
        }
    }

    TEST_F(AiConfigTest, IsCommandAllowedForRole_AllBranches)
    {
        AgentRole role{};
        EXPECT_FALSE(isCommandAllowedForRole(role, ""));
        EXPECT_FALSE(isCommandAllowedForRole(role, "build"));

        role.m_allowedCommands = { "build", "test" };
        EXPECT_FALSE(isCommandAllowedForRole(role, ""));
        EXPECT_FALSE(isCommandAllowedForRole(role, "deps"));
        EXPECT_TRUE(isCommandAllowedForRole(role, "build"));
        EXPECT_TRUE(isCommandAllowedForRole(role, "test"));
    }

    // =========================================================================
    // 3. TOML String & Array Helpers
    // =========================================================================

    TEST_F(AiConfigTest, TrimEscapeAndUnescapeTomlString_AllBranches)
    {
        EXPECT_EQ(trimConfigLine(""), "");
        EXPECT_EQ(trimConfigLine(" \t\r\n "), "");
        EXPECT_EQ(trimConfigLine("  hello world \r\n"), "hello world");

        EXPECT_EQ(escapeTomlString(""), "");
        const std::string raw{ "line1\nline2\r\t\"quoted\"\\slash" };
        const std::string escaped{ escapeTomlString(raw) };
        EXPECT_EQ(escaped, "line1\\nline2\\r\\t\\\"quoted\\\"\\\\slash");
        EXPECT_EQ(unescapeTomlString("\"" + escaped + "\""), raw);

        // Unquoted input & unknown escape sequence
        EXPECT_EQ(unescapeTomlString("plain_value"), "plain_value");
        EXPECT_EQ(unescapeTomlString("\"\\q\""), "q");
    }

    TEST_F(AiConfigTest, ParseAndFormatTomlStringArray_ValidInvalidAndEscapes)
    {
        // Invalid & empty arrays
        EXPECT_TRUE(parseTomlStringArray("").empty());
        EXPECT_TRUE(parseTomlStringArray("not_array").empty());
        EXPECT_TRUE(parseTomlStringArray("[unclosed").empty());
        EXPECT_TRUE(parseTomlStringArray("[]").empty());
        EXPECT_TRUE(parseTomlStringArray("[  ,  ]").empty());

        // Quoted items with embedded commas and escaped quotes + bare tokens
        const std::vector<std::string> parsed{
            parseTomlStringArray("[\"a,b\", \"c\\\"d\", bare_tok, ]")
        };
        ASSERT_EQ(parsed.size(), 3ULL);
        EXPECT_EQ(parsed[0], "a,b");
        EXPECT_EQ(parsed[1], "c\"d");
        EXPECT_EQ(parsed[2], "bare_tok");

        // Roundtrip format -> parse
        const std::vector<std::string> original{ "foo", "foo/tests", "path with \"quotes\" and \\ slash" };
        const std::string formatted{ formatTomlStringArray(original) };
        EXPECT_EQ(parseTomlStringArray(formatted), original);
        EXPECT_EQ(formatTomlStringArray({}), "[]");
    }

    // =========================================================================
    // 4. Config Parsing, Serialization & Disk Persistence (.spectre/ai.toml)
    // =========================================================================

    TEST_F(AiConfigTest, ResolveAiConfigPath_EmptyAndExplicit)
    {
        EXPECT_EQ(resolveAiConfigPath(""), std::filesystem::path{ "." } / ".spectre" / "ai.toml");
        EXPECT_EQ(resolveAiConfigPath("/work/repo"), std::filesystem::path{ "/work/repo" } / ".spectre" / "ai.toml");
    }

    TEST_F(AiConfigTest, ParseAndSerializeAiConfig_MinMaxInvalidAndRoundtrip)
    {
        // Empty input yields defaults
        {
            const AiConfig emptyParsed{ parseAiConfig("") };
            EXPECT_TRUE(emptyParsed.m_context.m_enabled);
            EXPECT_TRUE(emptyParsed.m_roles.empty());
        }

        // Malformed lines, comments (full, inline, and '#' inside quotes), min/max numbers, invalid fallbacks
        const std::string customToml{
            "# Leading comment\n"
            "invalid_line_without_equals\n"
            "[]\n"
            "[unknown.section]\n"
            "ignored = \"yes\"\n"
            "[ai]\n"
            "base_system_prompt = \"Prompt with # hash inside quotes\"\n"
            "[ai.llm]\n"
            "model_path = \"/models/qwen.gguf\" # inline comment\n"
            "max_context_tokens = 4294967295\n"
            "max_output_tokens = 0\n"
            "threads = not_a_number\n"
            "gpu_layers = -1\n"
            "temperature = 0.75\n"
            "prefix_caching = false\n"
            "[ai.context]\n"
            "enabled = true\n"
            "ast = false\n"
            "code_complexity = not_a_bool\n"
            "duplicate_code = false\n"
            "function_depth = false\n"
            "[ai.context.violations]\n"
            "directed_diamond = false\n"
            "duplicate_call = true\n"
            "pure_linear_chain = false\n"
            "short_function = false\n"
            "[ai.commands]\n"
            " = \"empty_key_ignored\"\n"
            "build = \"bazel build //...\"\n"
            "deps = \"bazel mod tidy\"\n"
            "[ai.roles.]\n"
            "[ai.roles.restricted]\n"
            "system_prompt = \"Scoped agent\"\n"
            "write_dirs = [\"foo\"]\n"
            "read_dirs = [\"foo/tests\"]\n"
            "deny_dirs = [\"foo/secret\"]\n"
            "allowed_commands = [\"build\"]\n"
            "[ai.roles.minimal_role]\n"
        };

        const AiConfig parsed{ parseAiConfig(customToml) };
        EXPECT_EQ(parsed.m_baseSystemPrompt, "Prompt with # hash inside quotes");
        EXPECT_EQ(parsed.m_llm.m_modelPath, "/models/qwen.gguf");
        EXPECT_EQ(parsed.m_llm.m_maxContextTokens, std::numeric_limits<uint32_t>::max());
        EXPECT_EQ(parsed.m_llm.m_maxOutputTokens, 0U);
        EXPECT_EQ(parsed.m_llm.m_threads, 0U);
        EXPECT_EQ(parsed.m_llm.m_gpuLayers, -1);
        EXPECT_FLOAT_EQ(parsed.m_llm.m_temperature, 0.75f);
        EXPECT_FALSE(parsed.m_llm.m_prefixCaching);

        EXPECT_TRUE(parsed.m_context.m_enabled);
        EXPECT_FALSE(parsed.m_context.m_includeAst);
        EXPECT_TRUE(parsed.m_context.m_includeCodeComplexity);
        EXPECT_FALSE(parsed.m_context.m_includeDuplicateCode);
        EXPECT_FALSE(parsed.m_context.m_includeFunctionDepth);

        EXPECT_FALSE(parsed.m_context.m_violationDirectedDiamond);
        EXPECT_TRUE(parsed.m_context.m_violationDuplicateCall);
        EXPECT_FALSE(parsed.m_context.m_violationPureLinearChain);
        EXPECT_FALSE(parsed.m_context.m_violationShortFunction);

        EXPECT_EQ(parsed.m_commands.size(), 2ULL);
        EXPECT_EQ(parsed.m_commands.at("build"), "bazel build //...");
        EXPECT_EQ(parsed.m_commands.at("deps"), "bazel mod tidy");

        ASSERT_EQ(parsed.m_roles.size(), 2ULL);
        const AgentRole* restricted{ parsed.findRole("restricted") };
        ASSERT_NE(restricted, nullptr);
        EXPECT_EQ(restricted->m_systemPrompt, "Scoped agent");
        EXPECT_EQ(restricted->m_writeDirs, (std::vector<std::string>{ "foo" }));
        EXPECT_EQ(restricted->m_readDirs, (std::vector<std::string>{ "foo/tests" }));
        EXPECT_EQ(restricted->m_denyDirs, (std::vector<std::string>{ "foo/secret" }));
        EXPECT_EQ(restricted->m_allowedCommands, (std::vector<std::string>{ "build" }));

        const AgentRole* minimal{ parsed.findRole("minimal_role") };
        ASSERT_NE(minimal, nullptr);
        EXPECT_TRUE(minimal->m_systemPrompt.empty());
        EXPECT_TRUE(minimal->m_writeDirs.empty());

        // Serialize -> Parse roundtrip
        const std::string serialized{ serializeAiConfig(parsed) };
        const AiConfig roundtripped{ parseAiConfig(serialized) };
        EXPECT_EQ(roundtripped.m_baseSystemPrompt, parsed.m_baseSystemPrompt);
        EXPECT_EQ(roundtripped.m_llm.m_modelPath, parsed.m_llm.m_modelPath);
        EXPECT_EQ(roundtripped.m_llm.m_maxContextTokens, parsed.m_llm.m_maxContextTokens);
        EXPECT_EQ(roundtripped.m_llm.m_gpuLayers, parsed.m_llm.m_gpuLayers);
        EXPECT_EQ(roundtripped.m_llm.m_prefixCaching, parsed.m_llm.m_prefixCaching);
        EXPECT_EQ(roundtripped.m_context.m_includeAst, parsed.m_context.m_includeAst);
        EXPECT_EQ(roundtripped.m_context.m_violationDirectedDiamond, parsed.m_context.m_violationDirectedDiamond);
        EXPECT_EQ(roundtripped.m_commands, parsed.m_commands);
        ASSERT_NE(roundtripped.findRole("restricted"), nullptr);
        EXPECT_EQ(roundtripped.findRole("restricted")->m_writeDirs, restricted->m_writeDirs);
        EXPECT_EQ(roundtripped.findRole("restricted")->m_readDirs, restricted->m_readDirs);
    }

    TEST_F(AiConfigTest, LoadOrCreateAndSaveAiConfig_DiskPersistenceAndErrors)
    {
        const std::filesystem::path expectedPath{ resolveAiConfigPath(m_tempDir) };
        EXPECT_FALSE(std::filesystem::exists(expectedPath));

        // First call auto-creates .spectre/ai.toml with defaults
        const AiConfig initial{ loadOrCreateAiConfig(m_tempDir) };
        EXPECT_TRUE(std::filesystem::is_regular_file(expectedPath));
        EXPECT_NE(initial.findRole("implementer"), nullptr);
        EXPECT_NE(initial.findRole("reviewer"), nullptr);

        // Modify and save
        AiConfig modified{ initial };
        modified.m_llm.m_modelPath = "/opt/models/coder.gguf";
        modified.m_context.m_includeDuplicateCode = false;
        ASSERT_TRUE(saveAiConfig(m_tempDir, modified));

        // Subsequent loadOrCreateAiConfig reads persisted file without clobbering
        const AiConfig reloaded{ loadOrCreateAiConfig(m_tempDir) };
        EXPECT_EQ(reloaded.m_llm.m_modelPath, "/opt/models/coder.gguf");
        EXPECT_FALSE(reloaded.m_context.m_includeDuplicateCode);

        // Invalid save target where workspaceRoot is an existing regular file -> returns false
        const std::filesystem::path blockingFile{ m_tempDir / "not_a_directory" };
        {
            std::ofstream out{ blockingFile, std::ios::binary };
            out << "block";
        }
        EXPECT_FALSE(saveAiConfig(blockingFile, modified));
    }
}