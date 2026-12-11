#include "completion/completion_engine.h"

#include <algorithm>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "search/fuzzy_match.h"

namespace rogue
{
    bool isCallableCompletionKind(const SymbolKind kind) noexcept
    {
        return kind == SymbolKind::Function || kind == SymbolKind::MemberFunction;
    }

    std::string extractFunctionParameterGhostText(const std::string_view detail)
    {
        if(detail.empty()) return "...";

        const size_t openParen{ detail.find('(') };
        if(openParen == std::string_view::npos) return "...";

        const std::string_view afterOpen{ detail.substr(openParen + 1ULL) };
        int32_t depth{ 1 };
        size_t closeRel{ std::string_view::npos };
        for(size_t i{ 0ULL }; i < afterOpen.size(); ++i)
        {
            if(afterOpen[i] == '(') ++depth;
            else if(afterOpen[i] == ')' && --depth == 0)
            {
                closeRel = i;
                break;
            }
        }

        const std::string_view raw{
            (closeRel != std::string_view::npos) ? afterOpen.substr(0ULL, closeRel) : afterOpen
        };

        std::string out{};
        out.reserve(raw.size());
        bool prevSpace{ false };

        for (const char ch : raw)
        {
            if(ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ')
            {
                if(!out.empty() && !prevSpace)
                {
                    out.push_back(' ');
                    prevSpace = true;
                }

                continue;
            }

            if(ch == ',')
            {
                while(!out.empty() && out.back() == ' ') out.pop_back();
                out.append(", ");
                prevSpace = true;
                continue;
            }

            if(prevSpace && ch == ')' && !out.empty() && out.back() == ' ')
            {
                out.pop_back();
            }

            out.push_back(ch);
            prevSpace = false;
        }

        while(!out.empty() && (out.back() == ' ' || out.back() == ','))
        {
            out.pop_back();
        }

        return out.empty() ? std::string{ "..." } : out;
    }

    std::string_view formatCompletionKindBadge(const SymbolKind kind) noexcept
    {
        switch(kind)
        {
        case SymbolKind::MemberVariable: return "[Field]";
        case SymbolKind::MemberFunction: return "[Method]";
        case SymbolKind::LocalVariable:  return "[Local]";
        case SymbolKind::Parameter:      return "[Param]";

        case SymbolKind::Function:       return "[Fn]";
        case SymbolKind::ClassOrStruct:  return "[Type]";
        case SymbolKind::Namespace:      return "[NS]";
        case SymbolKind::EnumConstant:   return "[Enum]";

        case SymbolKind::Unknown:
        default:                         return "[Sym]";
        }
    }

    CompletionTier classifyMemberCompletionTier(
        const SymbolKind kind,
        const bool isTypedTrigger,
        const bool isPrimaryType,
        const uint32_t inheritanceDepth) noexcept
    {
        if(!isTypedTrigger)
        {
            return (kind == SymbolKind::MemberVariable)
                ? CompletionTier::UntypedEnclosingMemberVar
                : CompletionTier::UntypedEnclosingMemberFunc;
        }

        if(isPrimaryType && inheritanceDepth == 0U)
        {
            if(kind == SymbolKind::MemberVariable) return CompletionTier::TypedDirectMemberVar;

            if(kind == SymbolKind::MemberFunction) return CompletionTier::TypedDirectMemberFunc;

            return CompletionTier::TypedDirectOther;
        }

        if(isPrimaryType)
        {
            if(kind == SymbolKind::MemberVariable) return CompletionTier::TypedInheritedMemberVar;

            if(kind == SymbolKind::MemberFunction) return CompletionTier::TypedInheritedMemberFunc;

            return CompletionTier::TypedSecondaryOther;
        }

        if(kind == SymbolKind::MemberVariable) return CompletionTier::TypedSecondaryMemberVar;

        if(kind == SymbolKind::MemberFunction) return CompletionTier::TypedSecondaryMemberFunc;

        return CompletionTier::TypedSecondaryOther;
    }

    bool scoreCompletionPrefix(
        const std::string_view prefix,
        const std::string_view candidateName,
        int32_t& outMatchScore) noexcept
    {
        if(candidateName.empty())
        {
            outMatchScore = 0;
            return false;
        }

        if(prefix.empty())
        {
            outMatchScore = 0;
            return true;
        }

        size_t bestPos{ std::string_view::npos };
        int32_t subScore{ 0 };
        if(scoreBestSubstringMatch(prefix, candidateName, subScore, bestPos))
        {
            outMatchScore = 10000 + subScore;
            return true;
        }

        int32_t fuzzyScore{ 0 };
        if(scoreBestFuzzyTokenMatch(prefix, candidateName, fuzzyScore, bestPos))
        {
            outMatchScore = 4000 + fuzzyScore;
            return true;
        }

        outMatchScore = 0;
        return false;
    }

    bool isImportedFilePath(const std::string_view candidateFilePath, const std::vector<std::string>& imports)
    {
        if(candidateFilePath.empty() || imports.empty()) return false;

        std::string normCand{ candidateFilePath };
        std::replace(normCand.begin(), normCand.end(), '\\', '/');
        while(normCand.starts_with("./")) normCand.erase(0ULL, 2ULL);
        if(normCand.empty()) return false;

        const size_t lastSlash{ normCand.rfind('/') };
        const size_t lastDot{ normCand.rfind('.') };
        const std::string_view candStem{
            (lastDot != std::string::npos && (lastSlash == std::string::npos || lastDot > lastSlash))
                ? std::string_view{ normCand }.substr(0ULL, lastDot)
                : std::string_view{ normCand }
        };

        for (const std::string& rawImp : imports)
        {
            if(rawImp.empty()) continue;

            std::string normImp{ rawImp };
            std::replace(normImp.begin(), normImp.end(), '\\', '/');
            while(normImp.starts_with("./")) normImp.erase(0ULL, 2ULL);
            while(normImp.starts_with("../")) normImp.erase(0ULL, 3ULL);

            if(normImp.empty()) continue;

            std::string slashImp{ normImp };
            if(slashImp.find('/') == std::string::npos && slashImp.find('.') != std::string::npos)
            {
                std::replace(slashImp.begin(), slashImp.end(), '.', '/');
            }

            const std::array<std::string_view, 2> haystacks{ normCand, candStem };
            const std::array<std::string_view, 2> needles{ normImp, slashImp };

            for(size_t k{ 0ULL }; k < 2ULL; ++k)
            {
                const std::string_view h{ haystacks[k] };
                const std::string_view n{ needles[k] };
                if(n.empty() || n.size() > h.size()) continue;

                if(h == n) return true;

                if(h.ends_with(n) && h[h.size() - n.size() - 1ULL] == '/') return true;
            }
        }
        return false;
    }

    std::vector<std::pair<std::string_view, uint32_t>> collectLiveTypeHierarchy(const std::string_view rootType, const std::vector<InheritanceEdge>& edges)
    {
        std::vector<std::pair<std::string_view, uint32_t>> hierarchy{};
        if(rootType.empty()) return hierarchy;

        std::unordered_set<std::string_view> visited{ rootType };
        std::queue<std::pair<std::string_view, uint32_t>> frontier{};
        frontier.emplace(rootType, 0U);

        while(!frontier.empty())
        {
            const auto [curType, depth]{ frontier.front() };
            frontier.pop();
            hierarchy.emplace_back(curType, depth);

            for (const InheritanceEdge& edge : edges)
            {
                if(edge.m_derivedType == curType && !edge.m_baseType.empty() && visited.insert(edge.m_baseType).second)
                {
                    frontier.emplace(edge.m_baseType, depth + 1U);
                }
            }
        }
        return hierarchy;
    }

    bool compareCompletionItemBetter(const CompletionItem& a, const CompletionItem& b) noexcept
    {
        if(a.m_score != b.m_score) return a.m_score > b.m_score;

        if(a.m_inheritanceDepth != b.m_inheritanceDepth) return a.m_inheritanceDepth < b.m_inheritanceDepth;

        if(a.m_fromLiveBuffer != b.m_fromLiveBuffer) return a.m_fromLiveBuffer;

        if(a.m_label != b.m_label) return a.m_label < b.m_label;

        return a.m_ownerType < b.m_ownerType;
    }

    CompletionResult generateCompletions(
        const AstContext& context,
        const RepoSymbolIndex* index,
        const CompletionOptions& options)
    {
        CompletionResult result{};
        result.m_trigger = context.m_trigger;
        result.m_replaceStart = context.m_replaceStart;
        result.m_replaceEnd = context.m_replaceEnd;

        result.m_prefix = context.m_prefix;

        const std::string activeFilePath{ normalizeRepoRelativePath(context.m_fileSymbols.m_relativePath) };
        const bool isTyped{ context.m_trigger != CompletionTrigger::Untyped };

        std::vector<RawCompletionCandidate> staged{};
        staged.reserve(128ULL);

        // 1. Unified class-member collection (handles both Typed receivers and Untyped enclosingType)
        std::vector<CandidateType> memberRoots{};
        if(isTyped)
        {
            memberRoots = context.m_candidateTypes;
        }
        else if(!context.m_enclosingType.empty())
        {
            memberRoots.push_back(CandidateType{ context.m_enclosingType, true });
        }

        for (const CandidateType& rootCand : memberRoots)
        {
            const auto liveHierarchy{ collectLiveTypeHierarchy(rootCand.m_typeName, context.m_fileSymbols.m_inheritance) };
            for (const auto& [typeName, depth] : liveHierarchy)
            {
                for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                {
                    if(sym.m_ownerType != typeName) continue;

                    if(!isTyped
                        && sym.m_kind != SymbolKind::MemberVariable
                        && sym.m_kind != SymbolKind::MemberFunction)
                    {
                        continue;
                    }

                    staged.push_back(RawCompletionCandidate{ .m_name = sym.m_name, .m_ownerType = sym.m_ownerType, .m_detail = !sym.m_signature.empty() ? sym.m_signature : sym.m_returnType, .m_filePath = sym.m_filePath, .m_kind = sym.m_kind, .m_tier = classifyMemberCompletionTier(
                        sym.m_kind,
                        isTyped,
                        rootCand.m_isPrimary,
                        depth), .m_inheritanceDepth = depth, .m_fromLiveBuffer = true });
                }
            }

            if(index)
            {
                for (const MemberMatch& mm : index->getMembersOfType(rootCand.m_typeName, true))
                {
                    const IndexedSymbol& sym{ mm.m_symbol };
                    if(!activeFilePath.empty() && sym.m_filePath == activeFilePath) continue;

                    if(!isTyped
                        && sym.m_kind != SymbolKind::MemberVariable
                        && sym.m_kind != SymbolKind::MemberFunction)
                    {
                        continue;
                    }

                    staged.push_back(RawCompletionCandidate{ .m_name = sym.m_name, .m_ownerType = sym.m_ownerType, .m_detail = !sym.m_signature.empty() ? sym.m_signature : sym.m_returnType, .m_filePath = sym.m_filePath, .m_kind = sym.m_kind, .m_tier = classifyMemberCompletionTier(
                        sym.m_kind,
                        isTyped,
                        rootCand.m_isPrimary,
                        mm.m_inheritanceDepth), .m_inheritanceDepth = mm.m_inheritanceDepth, .m_fromLiveBuffer = false });
                }
            }
        }

        // 2. Untyped locals, active-file declarations, imports, and repo fallback
        if(!isTyped)
        {
            for (const LocalBinding& loc : context.m_locals)
            {
                staged.push_back(RawCompletionCandidate{ .m_name = loc.m_name, .m_ownerType = {}, .m_detail = loc.m_rawType, .m_filePath = activeFilePath, .m_kind = loc.m_kind, .m_tier = CompletionTier::UntypedLocalOrParam, .m_inheritanceDepth = 0U, .m_fromLiveBuffer = true });
            }

            for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
            {
                if(sym.m_kind == SymbolKind::Function
                    || sym.m_kind == SymbolKind::ClassOrStruct
                    || sym.m_kind == SymbolKind::Namespace
                    || sym.m_kind == SymbolKind::EnumConstant)
                {
                    const CompletionTier tier{
                        (sym.m_kind == SymbolKind::Function)
                            ? CompletionTier::UntypedFileFunction
                            : CompletionTier::UntypedFileType
                    };
                    staged.push_back(RawCompletionCandidate{ .m_name = sym.m_name, .m_ownerType = sym.m_ownerType, .m_detail = !sym.m_signature.empty() ? sym.m_signature : sym.m_returnType, .m_filePath = sym.m_filePath, .m_kind = sym.m_kind, .m_tier = tier, .m_inheritanceDepth = 0U, .m_fromLiveBuffer = true });
                }
            }

            if(index)
            {
                for (const IndexedSymbol& sym : index->getAllSymbols())
                {
                    if(!activeFilePath.empty() && sym.m_filePath == activeFilePath) continue;

                    if(sym.m_kind == SymbolKind::MemberVariable || sym.m_kind == SymbolKind::MemberFunction)
                    {
                        continue;
                    }

                    const bool imported{ isImportedFilePath(sym.m_filePath, context.m_fileSymbols.m_imports) };
                    if(!imported && !options.m_includeRepoFallback) continue;

                    CompletionTier tier{ CompletionTier::UntypedRepoType };
                    if(sym.m_kind == SymbolKind::Function)
                    {
                        tier = imported ? CompletionTier::UntypedImportedFunction : CompletionTier::UntypedRepoFunction;
                    }
                    else if(imported)
                    {
                        tier = CompletionTier::UntypedImportedType;
                    }

                    staged.push_back(RawCompletionCandidate{ .m_name = sym.m_name, .m_ownerType = sym.m_ownerType, .m_detail = !sym.m_signature.empty() ? sym.m_signature : sym.m_returnType, .m_filePath = sym.m_filePath, .m_kind = sym.m_kind, .m_tier = tier, .m_inheritanceDepth = 0U, .m_fromLiveBuffer = false });
                }
            }
        }

        // 3. Single scoring, deduplication, and callable ghost-text pass
        std::unordered_map<std::string, size_t> dedupMap{};
        dedupMap.reserve(staged.size());

        for (RawCompletionCandidate& raw : staged)
        {
            int32_t matchScore{ 0 };
            if(!scoreCompletionPrefix(context.m_prefix, raw.m_name, matchScore))
            {
                continue;
            }

            const int32_t tierBase{ static_cast<int32_t>(raw.m_tier) * kCompletionTierStride };
            const int32_t depthPenalty{ static_cast<int32_t>(std::min<uint32_t>(raw.m_inheritanceDepth, 50U)) * 25 };
            const int32_t totalScore{ tierBase + matchScore - depthPenalty };

            std::string key{};
            key.reserve(raw.m_name.size() + raw.m_ownerType.size() + 3ULL);
            key.append(raw.m_name);
            key.push_back('\x1F');

            key.push_back(static_cast<char>(static_cast<uint8_t>(raw.m_kind) + '0'));
            key.push_back('\x1F');
            key.append(raw.m_ownerType);

            const bool callable{ isCallableCompletionKind(raw.m_kind) };
            std::string insText{ callable ? (raw.m_name + "()") : raw.m_name };
            std::string ghostText{ callable ? extractFunctionParameterGhostText(raw.m_detail) : std::string{} };

            const auto it{ dedupMap.find(key) };
            if(it != dedupMap.end())
            {
                CompletionItem& existing{ result.m_items[it->second] };
                if(existing.m_fromLiveBuffer && !raw.m_fromLiveBuffer) continue;

                const bool replace{
                    (raw.m_fromLiveBuffer && !existing.m_fromLiveBuffer) ||
                    (totalScore > existing.m_score) ||
                    (totalScore == existing.m_score && raw.m_inheritanceDepth < existing.m_inheritanceDepth) ||
                    (totalScore == existing.m_score && existing.m_detail.empty() && !raw.m_detail.empty())
                };
                if(replace)
                {
                    existing.m_insertText = std::move(insText);
                    existing.m_ghostText = std::move(ghostText);
                    existing.m_detail = std::move(raw.m_detail);
                    existing.m_filePath = std::move(raw.m_filePath);

                    existing.m_tier = raw.m_tier;
                    existing.m_score = totalScore;
                    existing.m_inheritanceDepth = raw.m_inheritanceDepth;
                    existing.m_fromLiveBuffer = raw.m_fromLiveBuffer;
                }

                continue;
            }

            dedupMap.emplace(std::move(key), result.m_items.size());
            result.m_items.push_back(CompletionItem{ .m_label = std::move(raw.m_name), .m_insertText = std::move(insText), .m_ghostText = std::move(ghostText), .m_detail = std::move(raw.m_detail), .m_ownerType = std::move(raw.m_ownerType), .m_filePath = std::move(raw.m_filePath), .m_kind = raw.m_kind, .m_tier = raw.m_tier, .m_score = totalScore, .m_inheritanceDepth = raw.m_inheritanceDepth, .m_fromLiveBuffer = raw.m_fromLiveBuffer });
        }

        std::sort(result.m_items.begin(), result.m_items.end(), &compareCompletionItemBetter);
        if(options.m_maxResults > 0ULL && result.m_items.size() > options.m_maxResults)
        {
            result.m_items.resize(options.m_maxResults);
        }

        return result;
    }

    CompletionResult generateCompletionsFromTree(
        const TSTree* tree,
        const std::string_view source,
        const Language lang,
        const size_t cursorByteOffset,
        const RepoSymbolIndex* index,
        const std::string_view relativePath,
        const CompletionOptions& options)
    {
        const AstContext ctx{
            buildAstContextFromTree(tree, source, lang, cursorByteOffset, index, relativePath)
        };
        return generateCompletions(ctx, index, options);
    }
}