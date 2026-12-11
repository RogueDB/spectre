#ifndef AI_LLM_CLIENT_H
#define AI_LLM_CLIENT_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ai/ai_config.h"

#if __has_include(<llama.h>)
#include <llama.h>
#define SPECTRE_HAS_LLAMA_HEADER 1
#else
#define SPECTRE_HAS_LLAMA_HEADER 0
#endif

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

    // Plain C callback pointer (zero std::function overhead; return false to abort stream)
    using LlmTokenCallbackFn = bool (*)(std::string_view tokenUtf8, void* userData);

    struct LlmEngineOps
    {
        void* (*m_create)(const LlmEngineConfig& config, std::string& outError){ nullptr };
        void (*m_destroy)(void* handle) noexcept{ nullptr };
        LlmGenerateResult (*m_generateStream)(
            void* handle,
            const LlmGenerateRequest& request,
            LlmTokenCallbackFn onToken,
            void* userData,
            const std::atomic<bool>* cancelFlag){ nullptr };
        uint32_t (*m_countTokens)(void* handle, std::string_view text) noexcept{ nullptr };
    };

    // Pure helpers (zero anonymous functions)
    [[nodiscard]] uint32_t estimateTokenCountFallback(std::string_view text) noexcept;
    [[nodiscard]] std::string formatFimPrompt(
        std::string_view prefix,
        std::string_view suffix,
        std::string_view contextHeader = {});
    [[nodiscard]] bool endsWithStopSequence(
        std::string_view text,
        std::span<const std::string> stopSequences,
        size_t& outStopLen) noexcept;

#if SPECTRE_HAS_LLAMA_HEADER
    void llamaWarnLogCallback(ggml_log_level level, const char* text, void* userData);
    void initLlamaBackendOnce();
    void clearCapturedLlamaLog();
    [[nodiscard]] std::string takeCapturedLlamaLog();
    [[nodiscard]] std::string formatPromptWithModelTemplate(
        const llama_model* model,
        const LlmGenerateRequest& request);
    [[nodiscard]] std::vector<llama_token> tokenizeLlamaText(
        const llama_vocab* vocab,
        std::string_view text,
        bool addSpecial,
        bool parseSpecial);
    void fillLlamaBatchTokens(
        llama_batch_ext* batch,
        const llama_token* tokens,
        int32_t nTokens,
        llama_pos startPos,
        bool outputLastLogits) noexcept;

    void* createStaticLlamaEngine(const LlmEngineConfig& config, std::string& outError);
    void destroyStaticLlamaEngine(void* rawHandle) noexcept;
    [[nodiscard]] uint32_t countStaticLlamaTokens(void* rawHandle, std::string_view text) noexcept;
    [[nodiscard]] LlmGenerateResult generateStaticLlamaStream(
        void* rawHandle,
        const LlmGenerateRequest& request,
        LlmTokenCallbackFn onToken,
        void* userData,
        const std::atomic<bool>* cancelFlag);
#endif

    [[nodiscard]] LlmEngineOps makeStaticLlmEngineOps() noexcept;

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
            LlmTokenCallbackFn onToken = nullptr,
            void* userData = nullptr,
            const std::atomic<bool>* cancelFlag = nullptr) const;

        [[nodiscard]] LlmGenerateResult completeFim(
            std::string_view systemPrompt,
            std::string_view contextHeader,
            std::string_view prefix,
            std::string_view suffix,
            uint32_t maxTokens = 256U,
            const std::atomic<bool>* cancelFlag = nullptr) const;

    private:
        LlmEngineOps m_ops{};
        LlmEngineConfig m_config{};
        void* m_handle{ nullptr };
        std::string m_lastError{};
    };
}

#endif // AI_LLM_CLIENT_H