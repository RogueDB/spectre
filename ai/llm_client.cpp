#include "ai/llm_client.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>

namespace rogue
{
    uint32_t estimateTokenCountFallback(const std::string_view text) noexcept
    {
        return text.empty() ? 0U : static_cast<uint32_t>((text.size() + 3ULL) / 4ULL);
    }

    std::string formatFimPrompt(
        const std::string_view prefix,
        const std::string_view suffix,
        const std::string_view contextHeader)
    {
        std::string out{};
        out.reserve(contextHeader.size() + prefix.size() + suffix.size() + 64ULL);
        out += "<|fim_prefix|>";
        if(!contextHeader.empty())
        {
            out.append(contextHeader.data(), contextHeader.size());
            if(contextHeader.back() != '\n') out.push_back('\n');
        }

        out.append(prefix.data(), prefix.size());
        out += "<|fim_suffix|>";
        out.append(suffix.data(), suffix.size());
        out += "<|fim_middle|>";

        return out;
    }

    bool endsWithStopSequence(
        const std::string_view text,
        const std::span<const std::string> stopSequences,
        size_t& outStopLen) noexcept
    {
        outStopLen = 0ULL;
        for (const std::string& stop : stopSequences)
        {
            if(!stop.empty() && text.size() >= stop.size() && text.ends_with(stop))
            {
                outStopLen = stop.size();
                return true;
            }
        }
        return false;
    }

#if SPECTRE_HAS_LLAMA_HEADER

    static std::mutex g_llamaLogMutex{};
    static std::string g_llamaLastLog{};
    static std::once_flag g_llamaInitOnce{};

    struct LlamaEngineHandle
    {
        llama_model* m_model{ nullptr };
        llama_context* m_ctx{ nullptr };
        const llama_vocab* m_vocab{ nullptr };
        uint32_t m_nCtx{ 4096U };
    };

    struct LlamaBatchExtDeleter
    {
        void operator()(llama_batch_ext* batch) const noexcept
        {
            if(batch) llama_batch_ext_free(batch);
        }
    };

    void llamaWarnLogCallback(const ggml_log_level level, const char* text, void*)
    {
        if(!text || text[0] == '\0' || level < GGML_LOG_LEVEL_WARN) return;

        std::lock_guard<std::mutex> lock{ g_llamaLogMutex };
        if(g_llamaLastLog.size() < 4096ULL)
        {
            g_llamaLastLog.append(text);
        }
    }

    void initLlamaBackendOnce()
    {
        llama_log_set(&llamaWarnLogCallback, nullptr);
        llama_backend_init();
    }

    void clearCapturedLlamaLog()
    {
        std::lock_guard<std::mutex> lock{ g_llamaLogMutex };
        g_llamaLastLog.clear();
    }

    std::string takeCapturedLlamaLog()
    {
        std::lock_guard<std::mutex> lock{ g_llamaLogMutex };
        std::string out{ std::move(g_llamaLastLog) };
        g_llamaLastLog.clear();
        const size_t first{ out.find_first_not_of(" \t\r\n") };

        if(first == std::string::npos) return {};

        const size_t last{ out.find_last_not_of(" \t\r\n") };
        return out.substr(first, (last - first) + 1ULL);
    }

    std::string formatPromptWithModelTemplate(const llama_model* model, const LlmGenerateRequest& request)
    {
        if(request.m_userPrompt.starts_with("<|fim_prefix|>"))
        {
            return request.m_userPrompt;
        }

        const char* tmpl{ model ? llama_model_chat_template(model, nullptr) : nullptr };
        if(tmpl && tmpl[0] != '\0')
        {
            std::vector<llama_chat_message> msgs{};
            if(!request.m_systemPrompt.empty())
            {
                msgs.push_back(llama_chat_message{ "system", request.m_systemPrompt.c_str() });
            }

            msgs.push_back(llama_chat_message{ "user", request.m_userPrompt.c_str() });

            std::string formatted(request.m_systemPrompt.size() + request.m_userPrompt.size() + 256ULL, '\0');
            for(int attempt{ 0 }; attempt < 2; ++attempt)
            {
                const int32_t written{ llama_chat_apply_template(
                    tmpl,
                    msgs.data(),
                    msgs.size(),
                    true,
                    formatted.data(),
                    static_cast<int32_t>(formatted.size())) };

                if(written <= 0) break;

                if(written <= static_cast<int32_t>(formatted.size()))
                {
                    formatted.resize(static_cast<size_t>(written));
                    return formatted;
                }

                formatted.resize(static_cast<size_t>(written));
            }
        }

        return request.m_systemPrompt.empty()
            ? request.m_userPrompt
            : (request.m_systemPrompt + "\n\n" + request.m_userPrompt);
    }

    std::vector<llama_token> tokenizeLlamaText(
        const llama_vocab* vocab,
        const std::string_view text,
        const bool addSpecial,
        const bool parseSpecial)
    {
        if(!vocab || text.empty()) return {};

        std::vector<llama_token> tokens(text.size() + 16ULL);
        for(int attempt{ 0 }; attempt < 2; ++attempt)
        {
            const int32_t n{ llama_tokenize(
                vocab,
                text.data(),
                static_cast<int32_t>(text.size()),
                tokens.data(),
                static_cast<int32_t>(tokens.size()),
                addSpecial,
                parseSpecial) };

            if(n >= 0)
            {
                tokens.resize(static_cast<size_t>(n));
                return tokens;
            }

            tokens.resize(static_cast<size_t>(-n));
        }
        return {};
    }

    void fillLlamaBatchTokens(
        llama_batch_ext* batch,
        const llama_token* tokens,
        const int32_t nTokens,
        const llama_pos startPos,
        const bool outputLastLogits) noexcept
    {
        llama_batch_ext_clear(batch);
        for(int32_t i{ 0 }; i < nTokens; ++i)
        {
            const int32_t idx{ llama_batch_ext_add_token(batch, 0, tokens[i]) };
            const llama_pos pos{ startPos + i };
            llama_batch_ext_set_pos(batch, idx, &pos);
        }
        if(outputLastLogits && nTokens > 0)
        {
            llama_batch_ext_set_output_logits(batch, nTokens - 1, true);
        }
    }

    void* createStaticLlamaEngine(const LlmEngineConfig& config, std::string& outError)
    {
        if(config.m_modelPath.empty())
        {
            outError = "Model path is empty in .spectre/ai.toml";
            return nullptr;
        }

        std::call_once(g_llamaInitOnce, &initLlamaBackendOnce);
        clearCapturedLlamaLog();

        llama_model_params mparams{ llama_model_default_params() };
        if(config.m_gpuLayers == 0 || !llama_supports_gpu_offload())
        {
            mparams.n_gpu_layers = 0;
        }
        else if(config.m_gpuLayers < 0)
        {
            mparams.n_gpu_layers = 999;
        }
        else
        {
            mparams.n_gpu_layers = config.m_gpuLayers;
        }

        llama_model* model{ llama_model_load_from_file(config.m_modelPath.c_str(), mparams) };
        llama_context* ctx{ nullptr };
        uint32_t resolvedCtx{ std::max(256U, config.m_maxContextTokens) };

        if(model)
        {
            llama_context_params cparams{ llama_context_default_params() };
            cparams.n_ctx = resolvedCtx;
            cparams.n_batch = std::min(cparams.n_ctx, 512U);
            cparams.type_k = GGML_TYPE_Q8_0;

            cparams.type_v = GGML_TYPE_Q8_0;
            cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;

            if(config.m_threads > 0U)
            {
                cparams.n_threads = static_cast<int32_t>(config.m_threads);
                cparams.n_threads_batch = static_cast<int32_t>(config.m_threads);
            }

            ctx = llama_init_from_model(model, cparams);
        }

        if(!model || !ctx)
        {
            const std::string log{ takeCapturedLlamaLog() };
            outError = model
                ? ("llama_init_from_model failed for: " + config.m_modelPath)
                : ("llama_model_load_from_file failed for: " + config.m_modelPath);

            if(!log.empty()) outError += "\n" + log;

            if(model) llama_model_free(model);

            return nullptr;
        }

        auto* handle{ new LlamaEngineHandle{} };
        handle->m_model = model;
        handle->m_ctx = ctx;
        handle->m_vocab = llama_model_get_vocab(model);

        handle->m_nCtx = resolvedCtx;
        return handle;
    }

    void destroyStaticLlamaEngine(void* rawHandle) noexcept
    {
        auto* handle{ static_cast<LlamaEngineHandle*>(rawHandle) };
        if(!handle) return;

        if(handle->m_ctx) llama_free(handle->m_ctx);

        if(handle->m_model) llama_model_free(handle->m_model);

        delete handle;
    }

    uint32_t countStaticLlamaTokens(void* rawHandle, const std::string_view text) noexcept
    {
        auto* handle{ static_cast<LlamaEngineHandle*>(rawHandle) };
        if(!handle || !handle->m_vocab) return estimateTokenCountFallback(text);

        return static_cast<uint32_t>(tokenizeLlamaText(handle->m_vocab, text, false, true).size());
    }

    LlmGenerateResult generateStaticLlamaStream(
        void* rawHandle,
        const LlmGenerateRequest& request,
        const LlmTokenCallbackFn onToken,
        void* userData,
        const std::atomic<bool>* cancelFlag)
    {
        LlmGenerateResult result{};
        auto* handle{ static_cast<LlamaEngineHandle*>(rawHandle) };
        if(!handle || !handle->m_ctx || !handle->m_vocab)
        {
            result.m_error = "llama.cpp engine is not initialized";
            return result;
        }

        clearCapturedLlamaLog();
        llama_memory_clear(llama_get_memory(handle->m_ctx), true);

        const std::string combinedPrompt{ formatPromptWithModelTemplate(handle->m_model, request) };
        const std::vector<llama_token> promptTokens{
            tokenizeLlamaText(handle->m_vocab, combinedPrompt, true, true)
        };

        if(promptTokens.empty())
        {
            result.m_error = "Failed to tokenize prompt";
            return result;
        }

        if(promptTokens.size() >= handle->m_nCtx)
        {
            result.m_error = "Prompt exceeds context window (" +
                std::to_string(promptTokens.size()) + " >= " +
                std::to_string(handle->m_nCtx) + ")";
            return result;
        }

        result.m_promptTokens = static_cast<uint32_t>(promptTokens.size());
        std::unique_ptr<llama_batch_ext, LlamaBatchExtDeleter> batch{
            llama_batch_ext_init(handle->m_ctx)
        };

        if(!batch)
        {
            result.m_error = "llama_batch_ext_init failed";
            return result;
        }

        llama_sampler_chain_params sparams{ llama_sampler_chain_default_params() };
        llama_sampler* smpl{ llama_sampler_chain_init(sparams) };
        if(request.m_temperature <= 0.0f)
        {
            llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
        }
        else
        {
            llama_sampler_chain_add(smpl, llama_sampler_init_temp(request.m_temperature));
            llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
        }

        const size_t nBatch{ static_cast<size_t>(llama_n_batch(handle->m_ctx)) };
        const uint32_t maxGen{ std::min(request.m_maxTokens, handle->m_nCtx - result.m_promptTokens) };

        size_t prefillOffset{ 0ULL };
        uint32_t genStep{ 0U };
        llama_pos decodePos{ static_cast<llama_pos>(promptTokens.size()) };
        bool decodeFailed{ false };

        char pieceBuf[256]{};

        // Unified prefill + decode loop (keeps fillLlamaBatchTokens & takeCapturedLlamaLog at 1 call site each)
        for(;;)
        {
            if(cancelFlag && cancelFlag->load(std::memory_order_acquire))
            {
                result.m_cancelled = true;
                break;
            }

            llama_token sampledToken{ 0 };
            const llama_token* stepTokens{ nullptr };
            int32_t stepCount{ 0 };
            llama_pos stepStartPos{ 0 };

            bool wantLogits{ true };

            if(prefillOffset < promptTokens.size())
            {
                const size_t remaining{ promptTokens.size() - prefillOffset };
                stepCount = static_cast<int32_t>(std::min(nBatch, remaining));
                stepTokens = promptTokens.data() + prefillOffset;
                stepStartPos = static_cast<llama_pos>(prefillOffset);

                prefillOffset += static_cast<size_t>(stepCount);
                wantLogits = (prefillOffset >= promptTokens.size());
            }
            else
            {
                if(genStep >= maxGen) break;

                ++genStep;

                sampledToken = llama_sampler_sample(smpl, handle->m_ctx, -1);
                if(llama_vocab_is_eog(handle->m_vocab, sampledToken))
                {
                    break;
                }

                const int32_t pieceLen{
                    llama_token_to_piece(handle->m_vocab, sampledToken, pieceBuf, sizeof(pieceBuf), 0, true)
                };
                if(pieceLen > 0)
                {
                    const std::string_view piece{ pieceBuf, static_cast<size_t>(pieceLen) };
                    ++result.m_completionTokens;
                    result.m_text.append(piece);

                    size_t stopLen{ 0ULL };
                    if(endsWithStopSequence(result.m_text, request.m_stopSequences, stopLen))
                    {
                        result.m_text.erase(result.m_text.size() - stopLen);
                        break;
                    }

                    if(onToken != nullptr && !onToken(piece, userData))
                    {
                        result.m_cancelled = true;
                        break;
                    }
                }

                stepTokens = &sampledToken;
                stepCount = 1;
                stepStartPos = decodePos++;
                wantLogits = true;
            }

            fillLlamaBatchTokens(batch.get(), stepTokens, stepCount, stepStartPos, wantLogits);
            if(llama_process(handle->m_ctx, LLAMA_PROCESS_TYPE_DECODE, batch.get()) != 0)
            {
                decodeFailed = true;
                break;
            }
        }

        llama_sampler_free(smpl);
        if(decodeFailed)
        {
            const std::string log{ takeCapturedLlamaLog() };
            result.m_error = "llama_process decode failed";
            if(!log.empty()) result.m_error += "\n" + log;

            return result;
        }

        result.m_success = !result.m_cancelled;
        return result;
    }

    LlmEngineOps makeStaticLlmEngineOps() noexcept
    {
        return LlmEngineOps{
            &createStaticLlamaEngine,
            &destroyStaticLlamaEngine,
            &generateStaticLlamaStream,
            &countStaticLlamaTokens
        };
    }

#else

    LlmEngineOps makeStaticLlmEngineOps() noexcept
    {
        return LlmEngineOps{};
    }

#endif

    LlmClient::LlmClient(const LlmEngineOps ops) noexcept
        : m_ops(ops)
    {
    }

    LlmClient::~LlmClient()
    {
        shutdown();
    }

    LlmClient::LlmClient(LlmClient&& other) noexcept
        : m_ops(other.m_ops)
        , m_config(std::move(other.m_config))
        , m_handle(other.m_handle)
        , m_lastError(std::move(other.m_lastError))
    {
        other.m_handle = nullptr;
    }

    LlmClient& LlmClient::operator=(LlmClient&& other) noexcept
    {
        if(this != &other)
        {
            shutdown();
            m_ops = other.m_ops;
            m_config = std::move(other.m_config);
            m_handle = other.m_handle;

            m_lastError = std::move(other.m_lastError);
            other.m_handle = nullptr;
        }

        return *this;
    }

    bool LlmClient::initialize(const LlmEngineConfig& config)
    {
        shutdown();
        m_config = config;
        m_lastError.clear();

        if(!m_ops.m_create || !m_ops.m_destroy || !m_ops.m_generateStream)
        {
            m_lastError = "llama.cpp engine ops are not bound";
            return false;
        }

        m_handle = m_ops.m_create(m_config, m_lastError);
        if(!m_handle && m_lastError.empty())
        {
            m_lastError = "Failed to initialize llama.cpp engine";
        }

        return m_handle != nullptr;
    }

    void LlmClient::shutdown() noexcept
    {
        if(m_handle && m_ops.m_destroy)
        {
            m_ops.m_destroy(m_handle);
        }

        m_handle = nullptr;
    }

    uint32_t LlmClient::countTokens(const std::string_view text) const noexcept
    {
        if(m_handle && m_ops.m_countTokens)
        {
            return m_ops.m_countTokens(m_handle, text);
        }

        return estimateTokenCountFallback(text);
    }

    LlmGenerateResult LlmClient::generateStream(
        const LlmGenerateRequest& request,
        const LlmTokenCallbackFn onToken,
        void* userData,
        const std::atomic<bool>* cancelFlag) const
    {
        if(!m_handle || !m_ops.m_generateStream)
        {
            LlmGenerateResult err{};
            err.m_error = m_lastError.empty() ? std::string{ "llama.cpp engine is not initialized" } : m_lastError;
            return err;
        }

        LlmGenerateRequest effectiveReq{ request };
        if(effectiveReq.m_maxTokens == 0U)
        {
            effectiveReq.m_maxTokens = m_config.m_maxOutputTokens;
        }

        return m_ops.m_generateStream(m_handle, effectiveReq, onToken, userData, cancelFlag);
    }

    LlmGenerateResult LlmClient::completeFim(
        const std::string_view systemPrompt,
        const std::string_view contextHeader,
        const std::string_view prefix,
        const std::string_view suffix,
        const uint32_t maxTokens,
        const std::atomic<bool>* cancelFlag) const
    {
        LlmGenerateRequest req{};
        req.m_systemPrompt.assign(systemPrompt.data(), systemPrompt.size());
        req.m_userPrompt = formatFimPrompt(prefix, suffix, contextHeader);
        req.m_maxTokens = maxTokens;

        req.m_temperature = 0.0f;
        req.m_stopSequences = { "<|fim_pad|>", "<|endoftext|>", "<|file_sep|>" };
        return generateStream(req, nullptr, nullptr, cancelFlag);
    }
}