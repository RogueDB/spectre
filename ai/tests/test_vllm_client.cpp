#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/llm_client.h"

namespace rogue
{
    class LlmClientTest : public ::testing::Test
    {
    protected:
        struct MockEngineState
        {
            bool m_failCreate{ false };
            bool m_leaveErrorEmptyOnFail{ false };
            uint32_t m_createCalls{ 0U };
            uint32_t m_destroyCalls{ 0U };
            uint32_t m_countTokensCalls{ 0U };
            uint32_t m_generateCalls{ 0U };
            LlmGenerateRequest m_lastRequest{};
            std::vector<std::string> m_tokensToEmit{ "Hello", " ", "world", "!" };
        };

        static inline MockEngineState* s_activeState{ nullptr };

        void SetUp() override
        {
            s_activeState = nullptr;
        }

        void TearDown() override
        {
            s_activeState = nullptr;
        }

        static void* mockCreate(const LlmEngineConfig&, std::string& outError)
        {
            MockEngineState* state{ s_activeState };
            if (!state)
            {
                outError = "Missing mock state";
                return nullptr;
            }
            ++state->m_createCalls;
            if (state->m_failCreate)
            {
                if (!state->m_leaveErrorEmptyOnFail)
                {
                    outError = "Simulated engine init failure";
                }
                return nullptr;
            }
            return state;
        }

        static void mockDestroy(void* handle) noexcept
        {
            auto* state{ static_cast<MockEngineState*>(handle) };
            if (state)
            {
                ++state->m_destroyCalls;
            }
        }

        static uint32_t mockCountTokens(void* handle, const std::string_view text) noexcept
        {
            auto* state{ static_cast<MockEngineState*>(handle) };
            if (state)
            {
                ++state->m_countTokensCalls;
            }
            return static_cast<uint32_t>(text.size() * 2ULL);
        }

        static LlmGenerateResult mockGenerateStream(
            void* handle,
            const LlmGenerateRequest& request,
            const LlmTokenCallback& onToken,
            const std::atomic<bool>* cancelFlag)
        {
            LlmGenerateResult res{};
            auto* state{ static_cast<MockEngineState*>(handle) };
            if (!state)
            {
                res.m_error = "Null handle";
                return res;
            }

            ++state->m_generateCalls;
            state->m_lastRequest = request;

            for (const std::string& tok : state->m_tokensToEmit)
            {
                if (cancelFlag && cancelFlag->load(std::memory_order_acquire))
                {
                    res.m_cancelled = true;
                    return res;
                }

                res.m_text += tok;
                ++res.m_completionTokens;

                size_t stopLen{ 0ULL };
                if (endsWithStopSequence(res.m_text, request.m_stopSequences, stopLen))
                {
                    res.m_text.erase(res.m_text.size() - stopLen);
                    res.m_success = true;
                    return res;
                }

                if (onToken && !onToken(tok))
                {
                    res.m_cancelled = true;
                    return res;
                }
            }

            res.m_promptTokens = estimateTokenCountFallback(request.m_userPrompt);
            res.m_success = true;
            return res;
        }

        [[nodiscard]] static LlmEngineOps makeMockOps(const bool includeCountTokens = true) noexcept
        {
            return LlmEngineOps{
                &LlmClientTest::mockCreate,
                &LlmClientTest::mockDestroy,
                &LlmClientTest::mockGenerateStream,
                includeCountTokens ? &LlmClientTest::mockCountTokens : nullptr
            };
        }

        [[nodiscard]] static LlmEngineConfig makeConfigForState(MockEngineState& state)
        {
            s_activeState = &state;
            LlmEngineConfig cfg{};
            cfg.m_modelPath = "/mock/model.gguf";
            cfg.m_maxContextTokens = 8192U;
            cfg.m_maxOutputTokens = 512U;
            cfg.m_prefixCaching = true;
            return cfg;
        }
    };

    // =========================================================================
    // 1. Free Helpers: Token Estimation, FIM Prompt Formatting, Stop Sequences
    // =========================================================================

    TEST_F(LlmClientTest, EstimateTokenCountFallback_MinMaxAndBoundaries)
    {
        EXPECT_EQ(estimateTokenCountFallback(""), 0U);
        EXPECT_EQ(estimateTokenCountFallback("a"), 1U);
        EXPECT_EQ(estimateTokenCountFallback("abcd"), 1U);
        EXPECT_EQ(estimateTokenCountFallback("abcde"), 2U);

        const std::string fourHundredBytes(400ULL, 'x');
        EXPECT_EQ(estimateTokenCountFallback(fourHundredBytes), 100U);
    }

    TEST_F(LlmClientTest, FormatFimPrompt_EmptyWithAndWithoutContextNewline)
    {
        // Minimal empty inputs
        EXPECT_EQ(formatFimPrompt("", "", ""), "<|fim_prefix|><|fim_suffix|><|fim_middle|>");

        // Context header without trailing newline gets '\n' appended
        EXPECT_EQ(
            formatFimPrompt("int x = ", ";", "// context"),
            "<|fim_prefix|>// context\nint x = <|fim_suffix|>;<|fim_middle|>");

        // Context header already ending with '\n' does not duplicate '\n'
        EXPECT_EQ(
            formatFimPrompt("return ", ";", "// context\n"),
            "<|fim_prefix|>// context\nreturn <|fim_suffix|>;<|fim_middle|>");
    }

    TEST_F(LlmClientTest, EndsWithStopSequence_AllBranches)
    {
        size_t stopLen{ 99ULL };

        // Empty text and empty stop list
        EXPECT_FALSE(endsWithStopSequence("", { "STOP" }, stopLen));
        EXPECT_EQ(stopLen, 0ULL);
        EXPECT_FALSE(endsWithStopSequence("hello", {}, stopLen));
        EXPECT_EQ(stopLen, 0ULL);

        // Empty stop entry and longer-than-text stop entry skipped safely
        EXPECT_FALSE(endsWithStopSequence("hi", { "", "VERY_LONG_STOP" }, stopLen));
        EXPECT_EQ(stopLen, 0ULL);

        // Non-matching suffix
        EXPECT_FALSE(endsWithStopSequence("hello world", { "foo", "bar" }, stopLen));
        EXPECT_EQ(stopLen, 0ULL);

        // Matching suffix reports exact stop length
        EXPECT_TRUE(endsWithStopSequence("output<|endoftext|>", { "<|fim_pad|>", "<|endoftext|>" }, stopLen));
        EXPECT_EQ(stopLen, std::string_view{ "<|endoftext|>" }.size());
    }

    // =========================================================================
    // 2. Lifecycle: Initialization, Error Handling, Shutdown & Move Semantics
    // =========================================================================

    TEST_F(LlmClientTest, UninitializedAndMissingOps_SafeFailures)
    {
        // Uninitialized client
        LlmClient uninit{ makeMockOps() };
        EXPECT_FALSE(uninit.isReady());
        EXPECT_TRUE(uninit.lastError().empty());
        EXPECT_EQ(uninit.countTokens("abcd"), 1U);

        const LlmGenerateResult genRes{ uninit.generate(LlmGenerateRequest{ "sys", "usr" }) };
        EXPECT_FALSE(genRes.m_success);
        EXPECT_FALSE(genRes.m_error.empty());

        // Null function pointers in LlmEngineOps
        LlmClient nullOpsClient{ LlmEngineOps{} };
        EXPECT_FALSE(nullOpsClient.initialize(LlmEngineConfig{}));
        EXPECT_FALSE(nullOpsClient.isReady());
        EXPECT_EQ(nullOpsClient.lastError(), "llm C ABI engine ops are not bound");

        // Static ops handle missing/empty model path cleanly
        LlmClient staticClient{ makeStaticLlmEngineOps() };
        EXPECT_FALSE(staticClient.initialize(LlmEngineConfig{}));
        EXPECT_FALSE(staticClient.isReady());
        EXPECT_FALSE(staticClient.lastError().empty());
    }

    TEST_F(LlmClientTest, Initialize_FailureBranchesReinitAndIdempotentShutdown)
    {
        MockEngineState state{};
        LlmClient client{ makeMockOps() };
        const LlmEngineConfig cfg{ makeConfigForState(state) };

        // Failure with custom error message
        state.m_failCreate = true;
        state.m_leaveErrorEmptyOnFail = false;
        EXPECT_FALSE(client.initialize(cfg));
        EXPECT_FALSE(client.isReady());
        EXPECT_EQ(client.lastError(), "Simulated engine init failure");

        // Failure with empty error message populates default message
        state.m_leaveErrorEmptyOnFail = true;
        EXPECT_FALSE(client.initialize(cfg));
        EXPECT_FALSE(client.isReady());
        EXPECT_EQ(client.lastError(), "Failed to initialize llm engine");

        // Successful init, re-init destroys prior handle, shutdown is idempotent
        state.m_failCreate = false;
        ASSERT_TRUE(client.initialize(cfg));
        EXPECT_TRUE(client.isReady());
        EXPECT_TRUE(client.lastError().empty());
        EXPECT_EQ(client.config().m_modelPath, "/mock/model.gguf");
        EXPECT_EQ(state.m_destroyCalls, 0U);

        ASSERT_TRUE(client.initialize(cfg));
        EXPECT_EQ(state.m_destroyCalls, 1U);

        client.shutdown();
        EXPECT_FALSE(client.isReady());
        EXPECT_EQ(state.m_destroyCalls, 2U);

        client.shutdown();
        EXPECT_EQ(state.m_destroyCalls, 2U);
    }

    TEST_F(LlmClientTest, MoveConstructionAndMoveAssignment_TransferOwnership)
    {
        MockEngineState state1{};
        MockEngineState state2{};

        LlmClient c1{ makeMockOps() };
        ASSERT_TRUE(c1.initialize(makeConfigForState(state1)));
        EXPECT_TRUE(c1.isReady());

        // Move construct c2 from c1
        LlmClient c2{ std::move(c1) };
        EXPECT_FALSE(c1.isReady());
        EXPECT_TRUE(c2.isReady());
        EXPECT_EQ(state1.m_destroyCalls, 0U);

        // Initialize c3 with state2, then move-assign c2 into c3 -> destroys state2
        LlmClient c3{ makeMockOps() };
        ASSERT_TRUE(c3.initialize(makeConfigForState(state2)));
        c3 = std::move(c2);
        EXPECT_FALSE(c2.isReady());
        EXPECT_TRUE(c3.isReady());
        EXPECT_EQ(state2.m_destroyCalls, 1U);
        EXPECT_EQ(state1.m_destroyCalls, 0U);

        c3.shutdown();
        EXPECT_EQ(state1.m_destroyCalls, 1U);
    }

    // =========================================================================
    // 3. Token Counting, Streaming Generation, Cancellation & FIM Completion
    // =========================================================================

    TEST_F(LlmClientTest, CountTokens_BoundCallbackVsFallback)
    {
        MockEngineState state{};

        // With m_countTokens bound
        {
            LlmClient client{ makeMockOps(true) };
            ASSERT_TRUE(client.initialize(makeConfigForState(state)));
            EXPECT_EQ(client.countTokens("abcd"), 8U);
            EXPECT_EQ(state.m_countTokensCalls, 1U);
        }

        // With m_countTokens null -> falls back to estimateTokenCountFallback
        {
            LlmClient client{ makeMockOps(false) };
            ASSERT_TRUE(client.initialize(makeConfigForState(state)));
            EXPECT_EQ(client.countTokens("abcd"), 1U);
        }
    }

    TEST_F(LlmClientTest, GenerateStream_TokensDefaultMaxTokensStopsAndCancellation)
    {
        MockEngineState state{};
        LlmClient client{ makeMockOps() };
        const LlmEngineConfig cfg{ makeConfigForState(state) };
        ASSERT_TRUE(client.initialize(cfg));

        // 1. Streaming with m_maxTokens == 0 inherits m_config.m_maxOutputTokens
        std::vector<std::string> streamed{};
        LlmGenerateRequest req{};
        req.m_systemPrompt = "System";
        req.m_userPrompt = "User";
        req.m_maxTokens = 0U;

        const LlmGenerateResult res{
            client.generateStream(req, [&](const std::string_view tok) -> bool
            {
                streamed.emplace_back(tok);
                return true;
            })
        };
        EXPECT_TRUE(res.m_success);
        EXPECT_FALSE(res.m_cancelled);
        EXPECT_EQ(res.m_text, "Hello world!");
        EXPECT_EQ(res.m_completionTokens, 4U);
        EXPECT_EQ(state.m_lastRequest.m_maxTokens, cfg.m_maxOutputTokens);
        EXPECT_EQ(streamed, (std::vector<std::string>{ "Hello", " ", "world", "!" }));

        // 2. Callback returning false aborts streaming immediately
        const LlmGenerateResult cbCancelRes{
            client.generateStream(req, [](const std::string_view) noexcept -> bool { return false; })
        };
        EXPECT_FALSE(cbCancelRes.m_success);
        EXPECT_TRUE(cbCancelRes.m_cancelled);

        // 3. Atomic cancelFlag aborts before emitting tokens
        std::atomic<bool> cancelFlag{ true };
        const LlmGenerateResult flagCancelRes{ client.generate(req, &cancelFlag) };
        EXPECT_FALSE(flagCancelRes.m_success);
        EXPECT_TRUE(flagCancelRes.m_cancelled);
        EXPECT_TRUE(flagCancelRes.m_text.empty());

        // 4. Stop sequence trims suffix and finishes generation cleanly
        state.m_tokensToEmit = { "answer", "<|STOP|>", "trailing" };
        req.m_maxTokens = 64U;
        req.m_stopSequences = { "<|STOP|>" };
        const LlmGenerateResult stopRes{ client.generate(req) };
        EXPECT_TRUE(stopRes.m_success);
        EXPECT_EQ(stopRes.m_text, "answer");
        EXPECT_EQ(state.m_lastRequest.m_maxTokens, 64U);
    }

    TEST_F(LlmClientTest, CompleteFim_FormatsPromptSetsStopSequencesAndReturnsCompletion)
    {
        MockEngineState state{};
        state.m_tokensToEmit = { "42", "<|endoftext|>" };

        LlmClient client{ makeMockOps() };
        ASSERT_TRUE(client.initialize(makeConfigForState(state)));

        const LlmGenerateResult fimRes{
            client.completeFim("FIM System", "int getValue();", "return ", ";", 128U)
        };

        EXPECT_TRUE(fimRes.m_success);
        EXPECT_EQ(fimRes.m_text, "42");
        EXPECT_EQ(state.m_lastRequest.m_systemPrompt, "FIM System");
        EXPECT_EQ(
            state.m_lastRequest.m_userPrompt,
            "<|fim_prefix|>int getValue();\nreturn <|fim_suffix|>;<|fim_middle|>");
        EXPECT_EQ(state.m_lastRequest.m_maxTokens, 128U);
        EXPECT_FLOAT_EQ(state.m_lastRequest.m_temperature, 0.0f);
        EXPECT_TRUE(state.m_lastRequest.m_usePrefixCache);
        EXPECT_EQ(
            state.m_lastRequest.m_stopSequences,
            (std::vector<std::string>{ "<|fim_pad|>", "<|endoftext|>", "<|file_sep|>" }));
    }
}