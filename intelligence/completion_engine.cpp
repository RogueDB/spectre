#include "intelligence/completion_engine.h"

#include <algorithm>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "algorithms/fuzzy_match.h"
#include "algorithms/metrics.h"

namespace rogue
{
	bool isCallableCompletionKind(const SymbolKind kind) noexcept
    {
        return kind == SymbolKind::Function || kind == SymbolKind::MemberFunction;
    }

    std::string extractFunctionParameterGhostText(const std::string_view detail)
    {
        auto flattenParams = [](const std::string_view raw) -> std::string {
            std::string out;
            out.reserve(raw.size());
            bool prevSpace{ false };

            for (const char ch : raw)
            {
                if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ')
                {
                    if (!out.empty() && !prevSpace)
                    {
                        out.push_back(' ');
                        prevSpace = true;
                    }
                    continue;
                }

                if (ch == ',')
                {
                    while (!out.empty() && out.back() == ' ')
                    {
                        out.pop_back();
                    }
                    out.append(", ");
                    prevSpace = true;
                    continue;
                }

                if (prevSpace && !out.empty() && out.back() == ' ' && (ch == ')' || ch == '&' || ch == '*'))
                {
                    // Keep space before & or * if preceded by a type name (e.g. "Buffer&", "size_t&")
                    if (ch == ')')
                    {
                        out.pop_back();
                    }
                }

                out.push_back(ch);
                prevSpace = false;
            }

            while (!out.empty() && (out.back() == ' ' || out.back() == ','))
            {
                out.pop_back();
            }
            return out;
        };

        if (detail.empty())
        {
            return "...";
        }

        const size_t openParen{ detail.find('(') };
        if (openParen == std::string_view::npos)
        {
            return "...";
        }

        const std::string_view afterOpen{ detail.substr(openParen + 1ULL) };
        int32_t depth{ 1 };
        size_t closeRel{ std::string_view::npos };
        for (size_t i{ 0ULL }; i < afterOpen.size(); ++i)
        {
            if (afterOpen[i] == '(')
            {
                ++depth;
            }
            else if (afterOpen[i] == ')')
            {
                --depth;
                if (depth == 0)
                {
                    closeRel = i;
                    break;
                }
            }
        }

        const std::string_view paramSlice{
            (closeRel != std::string_view::npos)
                ? afterOpen.substr(0ULL, closeRel)
                : afterOpen
        };

        const std::string flattened{ flattenParams(paramSlice) };
        return flattened.empty() ? std::string{ "..." } : flattened;
    }

    bool scoreCompletionPrefix(
        const std::string_view prefix,
        const std::string_view candidateName,
        int32_t& outMatchScore) noexcept
    {
        if (candidateName.empty())
        {
            outMatchScore = 0;
            return false;
        }

        if (prefix.empty())
        {
            outMatchScore = 0;
            return true;
        }

        int32_t subScore{ 0 };
        size_t bestPos{ std::string_view::npos };
        if (scoreBestSubstringMatch(prefix, candidateName, subScore, bestPos))
        {
            outMatchScore = 10000 + subScore;
            return true;
        }

        int32_t fuzzyScore{ 0 };
        if (scoreBestFuzzyTokenMatch(prefix, candidateName, fuzzyScore, bestPos))
        {
            outMatchScore = 4000 + fuzzyScore;
            return true;
        }

        outMatchScore = 0;
        return false;
    }

    int32_t computeCompletionScore(
        const CompletionTier tier,
        const int32_t matchScore,
        const uint32_t inheritanceDepth) noexcept
    {
        const int32_t tierBase{ static_cast<int32_t>(tier) * kCompletionTierStride };
        const int32_t depthPenalty{ static_cast<int32_t>(std::min<uint32_t>(inheritanceDepth, 50U)) * 25 };
        return tierBase + matchScore - depthPenalty;
    }

    std::string_view formatCompletionKindBadge(const SymbolKind kind) noexcept
    {
        switch (kind)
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

    bool isImportedFilePath(
        const std::string_view candidateFilePath,
        const std::vector<std::string>& imports)
    {
        if (candidateFilePath.empty() || imports.empty()) return false;

        const std::string normCandidate{ normalizeRelativePath(candidateFilePath) };
        if (normCandidate.empty()) return false;

        // Precompute stem without extension for language imports like Python/Java (`foo.bar` -> `foo/bar`)
        const size_t lastSlash{ normCandidate.rfind('/') };
        const size_t lastDot{ normCandidate.rfind('.') };
        const std::string_view candidateStem{
            (lastDot != std::string::npos && (lastSlash == std::string::npos || lastDot > lastSlash))
                ? std::string_view(normCandidate).substr(0ULL, lastDot)
                : std::string_view(normCandidate)
        };

        auto matchesSuffixBoundary = [](const std::string_view haystack, const std::string_view needle) noexcept -> bool {
            if (needle.empty() || needle.size() > haystack.size()) return false;
            if (haystack == needle) return true;
            if (haystack.ends_with(needle))
            {
                const size_t boundaryIdx{ haystack.size() - needle.size() - 1ULL };
                return haystack[boundaryIdx] == '/';
            }
            return false;
        };

        for (const std::string& rawImport : imports)
        {
            if (rawImport.empty()) continue;

            std::string normImp{ normalizeRelativePath(rawImport) };
            while (normImp.starts_with("../"))
            {
                normImp.erase(0ULL, 3ULL);
            }
            if (normImp.empty()) continue;

            if (matchesSuffixBoundary(normCandidate, normImp)) return true;

            // Dotted module path (e.g., `com.rogue.Editor` or `utils.math`) -> slash path
            if (normImp.find('/') == std::string::npos && normImp.find('.') != std::string::npos)
            {
                std::string slashImp{ normImp };
                std::replace(slashImp.begin(), slashImp.end(), '.', '/');
                if (matchesSuffixBoundary(candidateStem, slashImp)) return true;
            }
            else if (matchesSuffixBoundary(candidateStem, normImp))
            {
                return true;
            }
        }

        return false;
    }

    CompletionResult generateCompletions(
        const AstContext& context,
        const RepoSymbolIndex* index,
        const CompletionOptions& options)
    {
        CompletionResult result;
        result.m_trigger = context.m_trigger;
        result.m_replaceStart = context.m_replaceStart;
        result.m_replaceEnd = context.m_replaceEnd;
        result.m_prefix = context.m_prefix;

        const std::string activeFilePath{ normalizeRelativePath(context.m_fileSymbols.m_relativePath) };

        // Deduplication map keyed by (name, kind, ownerType) -> index in result.m_items
        std::unordered_map<std::string, size_t> dedupMap;

        auto makeDedupKey = [](const std::string_view name, const SymbolKind kind, const std::string_view owner) -> std::string {
            std::string key;
            key.reserve(name.size() + owner.size() + 3ULL);
            key.append(name);
            key.push_back('\x1F');
            key.push_back(static_cast<char>(static_cast<uint8_t>(kind) + '0'));
            key.push_back('\x1F');
            key.append(owner);
            return key;
        };

        auto addCandidate = [&](
                                const std::string_view name,
                                const SymbolKind kind,
                                const std::string_view ownerType,
                                const std::string_view detail,
                                const std::string_view filePath,
                                const CompletionTier tier,
                                const uint32_t inheritanceDepth,
                                const bool fromLiveBuffer) {
            int32_t matchScore{ 0 };
            if (!scoreCompletionPrefix(context.m_prefix, name, matchScore))
            {
                return;
            }

            const int32_t totalScore{ computeCompletionScore(tier, matchScore, inheritanceDepth) };
            const std::string key{ makeDedupKey(name, kind, ownerType) };
            const bool isCallable{ isCallableCompletionKind(kind) };
            const std::string computedInsertText{
                isCallable ? (std::string(name) + "()") : std::string(name)
            };
            const std::string computedGhostText{
                isCallable ? extractFunctionParameterGhostText(detail) : std::string{}
            };

            const auto it{ dedupMap.find(key) };
            if (it != dedupMap.end())
            {
                CompletionItem& existing{ result.m_items[it->second] };
                // Live buffer truth always beats stale index entries for the same symbol key
                if (existing.m_fromLiveBuffer && !fromLiveBuffer)
                {
                    return;
                }
                const bool shouldReplace{
                    (fromLiveBuffer && !existing.m_fromLiveBuffer) ||
                    (totalScore > existing.m_score) ||
                    (totalScore == existing.m_score && inheritanceDepth < existing.m_inheritanceDepth) ||
                    (totalScore == existing.m_score && existing.m_detail.empty() && !detail.empty())
                };
                if (shouldReplace)
                {
                    existing.m_insertText = computedInsertText;
                    existing.m_ghostText = computedGhostText;
                    existing.m_detail = std::string(detail);
                    existing.m_filePath = std::string(filePath);
                    existing.m_tier = tier;
                    existing.m_score = totalScore;
                    existing.m_inheritanceDepth = inheritanceDepth;
                    existing.m_fromLiveBuffer = fromLiveBuffer;
                }
                return;
            }

            CompletionItem item;
            item.m_label = std::string(name);
            item.m_insertText = computedInsertText;
            item.m_ghostText = computedGhostText;
            item.m_detail = std::string(detail);
            item.m_ownerType = std::string(ownerType);
            item.m_filePath = std::string(filePath);
            item.m_kind = kind;
            item.m_tier = tier;
            item.m_score = totalScore;
            item.m_inheritanceDepth = inheritanceDepth;
            item.m_fromLiveBuffer = fromLiveBuffer;

            dedupMap.emplace(key, result.m_items.size());
            result.m_items.push_back(std::move(item));
        };

        auto detailForSymbol = [](const IndexedSymbol& sym) -> std::string_view {
            if (!sym.m_signature.empty()) return sym.m_signature;
            if (!sym.m_returnType.empty()) return sym.m_returnType;
            return {};
        };

        // Helper: BFS over live file inheritance edges so unsaved base classes work even without RepoSymbolIndex
        auto collectLiveTypeHierarchy = [&](const std::string_view rootType) -> std::vector<std::pair<std::string_view, uint32_t>> {
            std::vector<std::pair<std::string_view, uint32_t>> hierarchy;
            if (rootType.empty()) return hierarchy;

            std::unordered_set<std::string_view> visited;
            std::queue<std::pair<std::string_view, uint32_t>> q;
            visited.insert(rootType);
            q.emplace(rootType, 0U);

            while (!q.empty())
            {
                const auto [curType, depth]{ q.front() };
                q.pop();
                hierarchy.emplace_back(curType, depth);

                for (const InheritanceEdge& edge : context.m_fileSymbols.m_inheritance)
                {
                    if (edge.m_derivedType == curType && !edge.m_baseType.empty() && visited.insert(edge.m_baseType).second)
                    {
                        q.emplace(edge.m_baseType, depth + 1U);
                    }
                }
            }
            return hierarchy;
        };

        if (context.m_trigger != CompletionTrigger::Untyped)
        {
            // =================================================================
            // TYPED COMPLETION (., ->, ::)
            // =================================================================
            auto typedTierFor = [](const SymbolKind kind, const bool isPrimary, const uint32_t depth) noexcept -> CompletionTier {
                if (isPrimary && depth == 0U)
                {
                    if (kind == SymbolKind::MemberVariable) return CompletionTier::TypedDirectMemberVar;
                    if (kind == SymbolKind::MemberFunction) return CompletionTier::TypedDirectMemberFunc;
                    return CompletionTier::TypedDirectOther;
                }
                if (isPrimary)
                {
                    if (kind == SymbolKind::MemberVariable) return CompletionTier::TypedInheritedMemberVar;
                    if (kind == SymbolKind::MemberFunction) return CompletionTier::TypedInheritedMemberFunc;
                    return CompletionTier::TypedSecondaryOther;
                }
                if (kind == SymbolKind::MemberVariable) return CompletionTier::TypedSecondaryMemberVar;
                if (kind == SymbolKind::MemberFunction) return CompletionTier::TypedSecondaryMemberFunc;
                return CompletionTier::TypedSecondaryOther;
            };

            for (const CandidateType& cand : context.m_candidateTypes)
            {
                // 1. Live buffer members (direct + live-file inherited)
                const auto liveHierarchy{ collectLiveTypeHierarchy(cand.m_typeName) };
                for (const auto& [typeName, depth] : liveHierarchy)
                {
                    for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                    {
                        if (sym.m_ownerType != typeName) continue;
                        addCandidate(
                            sym.m_name,
                            sym.m_kind,
                            sym.m_ownerType,
                            detailForSymbol(sym),
                            sym.m_filePath,
                            typedTierFor(sym.m_kind, cand.m_isPrimary, depth),
                            depth,
                            true
                        );
                    }
                }

                // 2. RepoSymbolIndex members (direct + transitive inherited)
                if (index)
                {
                    const auto indexedMembers{ index->getMembersOfType(cand.m_typeName, true) };
                    for (const MemberMatch& mm : indexedMembers)
                    {
                        const IndexedSymbol& sym{ mm.m_symbol };
                        // Skip stale index records belonging to the active buffer being edited
                        if (!activeFilePath.empty() && sym.m_filePath == activeFilePath)
                        {
                            continue;
                        }
                        addCandidate(
                            sym.m_name,
                            sym.m_kind,
                            sym.m_ownerType,
                            detailForSymbol(sym),
                            sym.m_filePath,
                            typedTierFor(sym.m_kind, cand.m_isPrimary, mm.m_inheritanceDepth),
                            mm.m_inheritanceDepth,
                            false
                        );
                    }
                }
            }
        }
        else
        {
            // =================================================================
            // UNTYPED COMPLETION
            // =================================================================

            // 1. Enclosing class members (live buffer first, then index)
            if (!context.m_enclosingType.empty())
            {
                const auto liveHierarchy{ collectLiveTypeHierarchy(context.m_enclosingType) };
                for (const auto& [typeName, depth] : liveHierarchy)
                {
                    for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                    {
                        if (sym.m_ownerType != typeName) continue;
                        if (sym.m_kind != SymbolKind::MemberVariable && sym.m_kind != SymbolKind::MemberFunction)
                        {
                            continue;
                        }
                        const CompletionTier tier{
                            (sym.m_kind == SymbolKind::MemberVariable)
                                ? CompletionTier::UntypedEnclosingMemberVar
                                : CompletionTier::UntypedEnclosingMemberFunc
                        };
                        addCandidate(
                            sym.m_name,
                            sym.m_kind,
                            sym.m_ownerType,
                            detailForSymbol(sym),
                            sym.m_filePath,
                            tier,
                            depth,
                            true
                        );
                    }
                }

                if (index)
                {
                    const auto enclosingMembers{ index->getMembersOfType(context.m_enclosingType, true) };
                    for (const MemberMatch& mm : enclosingMembers)
                    {
                        const IndexedSymbol& sym{ mm.m_symbol };
                        if (!activeFilePath.empty() && sym.m_filePath == activeFilePath) continue;
                        if (sym.m_kind != SymbolKind::MemberVariable && sym.m_kind != SymbolKind::MemberFunction)
                        {
                            continue;
                        }
                        const CompletionTier tier{
                            (sym.m_kind == SymbolKind::MemberVariable)
                                ? CompletionTier::UntypedEnclosingMemberVar
                                : CompletionTier::UntypedEnclosingMemberFunc
                        };
                        addCandidate(
                            sym.m_name,
                            sym.m_kind,
                            sym.m_ownerType,
                            detailForSymbol(sym),
                            sym.m_filePath,
                            tier,
                            mm.m_inheritanceDepth,
                            false
                        );
                    }
                }
            }

            // 2. Local variables and parameters
            for (const LocalBinding& loc : context.m_locals)
            {
                addCandidate(
                    loc.m_name,
                    loc.m_kind,
                    "",
                    loc.m_rawType,
                    activeFilePath,
                    CompletionTier::UntypedLocalOrParam,
                    0U,
                    true
                );
            }

            // 3. Active file standalone functions & types
            for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
            {
                if (sym.m_kind == SymbolKind::Function)
                {
                    addCandidate(
                        sym.m_name,
                        sym.m_kind,
                        sym.m_ownerType,
                        detailForSymbol(sym),
                        sym.m_filePath,
                        CompletionTier::UntypedFileFunction,
                        0U,
                        true
                    );
                }
                else if (sym.m_kind == SymbolKind::ClassOrStruct ||
                         sym.m_kind == SymbolKind::Namespace ||
                         sym.m_kind == SymbolKind::EnumConstant)
                {
                    addCandidate(
                        sym.m_name,
                        sym.m_kind,
                        sym.m_ownerType,
                        detailForSymbol(sym),
                        sym.m_filePath,
                        CompletionTier::UntypedFileType,
                        0U,
                        true
                    );
                }
            }

            // 4. Imported dependencies & repo-wide fallback
            if (index)
            {
                const std::vector<IndexedSymbol> allSymbols{ index->getAllSymbols() };
                for (const IndexedSymbol& sym : allSymbols)
                {
                    if (!activeFilePath.empty() && sym.m_filePath == activeFilePath) continue;

                    // Skip private/unrelated class members in untyped global scope
                    if (sym.m_kind == SymbolKind::MemberVariable || sym.m_kind == SymbolKind::MemberFunction)
                    {
                        continue;
                    }

                    const bool isImported{ isImportedFilePath(sym.m_filePath, context.m_fileSymbols.m_imports) };
                    if (!isImported && !options.m_includeRepoFallback)
                    {
                        continue;
                    }

                    CompletionTier tier{ CompletionTier::UntypedRepoType };
                    if (sym.m_kind == SymbolKind::Function)
                    {
                        tier = isImported ? CompletionTier::UntypedImportedFunction : CompletionTier::UntypedRepoFunction;
                    }
                    else
                    {
                        tier = isImported ? CompletionTier::UntypedImportedType : CompletionTier::UntypedRepoType;
                    }

                    addCandidate(
                        sym.m_name,
                        sym.m_kind,
                        sym.m_ownerType,
                        detailForSymbol(sym),
                        sym.m_filePath,
                        tier,
                        0U,
                        false
                    );
                }
            }
        }

        // Deterministic sort: highest score first, then shallowest inheritance, live before stale, then label
        std::sort(result.m_items.begin(), result.m_items.end(), [](const CompletionItem& a, const CompletionItem& b) {
            if (a.m_score != b.m_score) return a.m_score > b.m_score;
            if (a.m_inheritanceDepth != b.m_inheritanceDepth) return a.m_inheritanceDepth < b.m_inheritanceDepth;
            if (a.m_fromLiveBuffer != b.m_fromLiveBuffer) return a.m_fromLiveBuffer;
            if (a.m_label != b.m_label) return a.m_label < b.m_label;
            return a.m_ownerType < b.m_ownerType;
        });

        if (options.m_maxResults > 0ULL && result.m_items.size() > options.m_maxResults)
        {
            result.m_items.resize(options.m_maxResults);
        }

        return result;
    }

    CompletionResult generateCompletionsForSource(
        const std::string_view source,
        const Language lang,
        const size_t cursorByteOffset,
        const RepoSymbolIndex* index,
        const std::string_view relativePath,
        const CompletionOptions& options)
    {
        const AstContext ctx{ extractAstContext(source, lang, cursorByteOffset, index, relativePath) };
        return generateCompletions(ctx, index, options);
    }

    CompletionResult generateCompletionsForBuffer(
        const Buffer& buffer,
        const size_t cursorByteOffset,
        const RepoSymbolIndex* index,
        const std::string_view relativePath,
        const CompletionOptions& options)
    {
        const AstContext ctx{ extractAstContextFromBuffer(buffer, cursorByteOffset, index, relativePath) };
        return generateCompletions(ctx, index, options);
    }
}
