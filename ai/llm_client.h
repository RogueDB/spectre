#ifndef AI_LLM_CLIENT_H
#define AI_LLM_CLIENT_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "ai/ai_config.h"

namespace rogue
{
    struct LlmGenerateRequest
    {
        std::string m_systemPrompt{};
        std::string m_userPrompt{};
        uint32_t m_maxTokens{ 4096U };
        float m_temperature{ 0.2f };
        std::vector<std::string> m_stopSequences{};
    };

    struct LlmGenerateResult
    {
        bool m_success{ false };
        bool m_cancelled{ false };
        std::string m_text{};
        std::string m_error{};
        uint32_t m_promptTokens{ 0U };
        uint32_t m_completionTokens{ 0U };
    };

    // Returning false from the callback aborts streaming immediately.
    using LlmTokenCallback = std::function<bool(std::string_view tokenUtf8)>;

    // C-compatible function pointer table binding Spectre directly to static llama.cpp
    // in production and allowing deterministic mock injection in unit tests.
    struct LlmEngineOps
    {
        void* (*m_create)(const LlmEngineConfig& config, std::string& outError){ nullptr };
        void (*m_destroy)(void* handle) noexcept{ nullptr };
        LlmGenerateResult (*m_generateStream)(
            void* handle,
            const LlmGenerateRequest& request,
            const LlmTokenCallback& onToken,
            const std::atomic<bool>* cancelFlag){ nullptr };
        uint32_t (*m_countTokens)(void* handle, std::string_view text) noexcept{ nullptr };
    };

    // --- Free Helpers ---
    [[nodiscard]] LlmEngineOps makeStaticLlmEngineOps() noexcept;
    [[nodiscard]] uint32_t estimateTokenCountFallback(std::string_view text) noexcept;

    [[nodiscard]] std::string formatFimPrompt(
        std::string_view prefix,
        std::string_view suffix,
        std::string_view contextHeader = {});

    [[nodiscard]] bool endsWithStopSequence(
        std::string_view text,
        const std::vector<std::string>& stopSequences,
        size_t& outStopLen) noexcept;

    // Direct in-process wrapper around @llama_cpp//:llama_cpp (libllama.a).
    class LlmClient
    {
    public:
        explicit LlmClient(LlmEngineOps ops = makeStaticLlmEngineOps()) noexcept;
        ~LlmClient();

        LlmClient(const LlmClient&) = delete;
        LlmClient& operator=(const LlmClient&) = delete;

        LlmClient(LlmClient&& other) noexcept;
        LlmClient& operator=(LlmClient&& other) noexcept;

        [[nodiscard]] bool initialize(const LlmEngineConfig& config);
        void shutdown() noexcept;

        [[nodiscard]] bool isReady() const noexcept { return m_handle != nullptr; }
        [[nodiscard]] const std::string& lastError() const noexcept { return m_lastError; }
        [[nodiscard]] const LlmEngineConfig& config() const noexcept { return m_config; }

        [[nodiscard]] uint32_t countTokens(std::string_view text) const noexcept;

        [[nodiscard]] LlmGenerateResult generateStream(
            const LlmGenerateRequest& request,
            const LlmTokenCallback& onToken,
            const std::atomic<bool>* cancelFlag = nullptr) const;

        [[nodiscard]] LlmGenerateResult generate(
            const LlmGenerateRequest& request,
            const std::atomic<bool>* cancelFlag = nullptr) const;

        [[nodiscard]] LlmGenerateResult completeFim(
            std::string_view systemPrompt,
            std::string_view contextHeader,
            std::string_view prefix,
            std::string_view suffix,
            uint32_t maxTokens = 256U,
            const std::atomic<bool>* cancelFlag = nullptr) const;

    private:
        void moveFrom(LlmClient& other) noexcept;

        LlmEngineOps m_ops{};
        LlmEngineConfig m_config{};
        void* m_handle{ nullptr };
        std::string m_lastError{};
    };
}

#endif // AI_LLM_CLIENT_H