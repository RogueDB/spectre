#include "ai/graph_rag.h"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <utility>

#include "indexing/symbol_extractor.h"

namespace rogue
{
    std::string_view formatContextScopeLabel(const ContextScope scope) noexcept
    {
        switch(scope)
        {
        case ContextScope::Function:    return "function";
        case ContextScope::ClassOrType: return "class";
        case ContextScope::File:
        default:                        return "file";
        }
    }

    std::string_view formatViolationKindLabel(const ViolationKind kind) noexcept
    {
        switch(kind)
        {
        case ViolationKind::DirectedDiamond: return "DirectedDiamond";
        case ViolationKind::DuplicateCall:   return "DuplicateCall";
        case ViolationKind::PureLinearChain: return "PureLinearChain";
        case ViolationKind::ShortFunction:   return "ShortFunction";

        default:                             return "Violation";
        }
    }

    uint32_t estimatePromptTokens(const std::string_view text) noexcept
    {
        return text.empty() ? 0U : static_cast<uint32_t>((text.size() + 3ULL) / 4ULL);
    }

    GraphRagFileMetrics buildGraphRagFileMetrics(
        const FileAnalysisResult& fileResult,
        const std::span<const AnalysisViolation> repoViolations,
        const std::string_view workspaceRoot)
    {
        GraphRagFileMetrics out{};
        out.m_totalComplexity = fileResult.m_totalComplexity;
        out.m_duplicationPercent = static_cast<float>(fileResult.duplicationRatio() * 100.0);
        out.m_functions = fileResult.m_functions;

        const std::string targetKey{ normalizeAnalysisPath(fileResult.m_filePath, workspaceRoot) };
        for (const AnalysisViolation& v : repoViolations)
        {
            if(normalizeAnalysisPath(v.m_filePath, workspaceRoot) == targetKey)
            {
                out.m_violations.push_back(GraphRagViolation{ .m_kind = v.m_kind, .m_line = v.m_line, .m_functionName = v.m_functionName, .m_message = v.m_summary });
            }
        }
        return out;
    }

    ResolvedCursorScope resolveCursorScopeFromTree(
        const TSTree* tree,
        const std::string_view source,
        const size_t cursorByteOffset)
    {
        ResolvedCursorScope scope{};
        const size_t clamped{ std::min(cursorByteOffset, source.size()) };

        uint32_t line{ 1U };
        for(size_t i{ 0ULL }; i < clamped; ++i)
        {
            if(source[i] == '\n') ++line;
        }

        scope.m_cursorLine = line;

        if(!tree || source.empty()) return scope;

        const TSNode root{ ts_tree_root_node(tree) };
        if(ts_node_is_null(root)) return scope;

        const uint32_t probeByte{
            static_cast<uint32_t>(std::min(clamped, source.size() - 1UL))
        };
        TSNode cur{ ts_node_descendant_for_byte_range(root, probeByte, probeByte) };

        TSNode innermostFn{};
        TSNode innermostType{};

        while(!ts_node_is_null(cur))
        {
            const std::string_view kind{ ts_node_type(cur) };
            const size_t sByte{ static_cast<size_t>(ts_node_start_byte(cur)) };
            const size_t eByte{ static_cast<size_t>(ts_node_end_byte(cur)) };

            if(clamped >= sByte && clamped <= eByte)
            {
                if(ts_node_is_null(innermostFn) && isMetricFunctionKind(kind))
                {
                    innermostFn = cur;
                }

                if(ts_node_is_null(innermostType) && isMetricTypeScopeKind(kind))
                {
                    innermostType = cur;
                }
            }

            cur = ts_node_parent(cur);
        }

        if(!ts_node_is_null(innermostType))
        {
            TSNode nm{ ts_node_child_by_field_name(innermostType, "name", 4U) };
            if(ts_node_is_null(nm)) nm = ts_node_child_by_field_name(innermostType, "type", 4U);

            scope.m_enclosingTypeName = extractLeafTypeIdentifierFromAst(nm, source);
        }

        if(!ts_node_is_null(innermostFn))
        {
            std::string resolvedOwner{};
            scope.m_scope = ContextScope::Function;
            scope.m_fnStartByte = static_cast<size_t>(ts_node_start_byte(innermostFn));
            scope.m_fnEndByte = std::min<size_t>(static_cast<size_t>(ts_node_end_byte(innermostFn)), source.size());

            scope.m_fnStartLine = ts_node_start_point(innermostFn).row + 1U;
            scope.m_fnEndLine = ts_node_end_point(innermostFn).row + 1U;
            scope.m_functionName = extractAstFunctionIdentity(
                innermostFn,
                source,
                scope.m_enclosingTypeName,
                resolvedOwner);

            if(scope.m_enclosingTypeName.empty() && !resolvedOwner.empty())
            {
                scope.m_enclosingTypeName = std::move(resolvedOwner);
            }

            return scope;
        }

        if(!scope.m_enclosingTypeName.empty())
        {
            scope.m_scope = ContextScope::ClassOrType;
        }

        return scope;
    }

    const FunctionMetrics* matchExactFunctionMetrics(const ResolvedCursorScope& scope, const std::span<const FunctionMetrics> functions) noexcept
    {
        if(scope.m_scope != ContextScope::Function || functions.empty()) return nullptr;

        const FunctionMetrics* best{ nullptr };
        uint32_t bestDistance{ UINT32_MAX };
        uint32_t bestSpan{ UINT32_MAX };
        const std::string_view targetShort{ unqualifiedSymbolTail(scope.m_functionName) };

        for (const FunctionMetrics& fn : functions)
        {
            const bool overlaps{
                fn.m_startLine <= scope.m_fnEndLine && fn.m_endLine >= scope.m_fnStartLine
            };
            const bool cursorInside{
                scope.m_cursorLine >= fn.m_startLine && scope.m_cursorLine <= fn.m_endLine
            };

            if(!overlaps && !cursorInside) continue;

            const uint32_t lineDiff{
                (fn.m_startLine > scope.m_fnStartLine)
                    ? (fn.m_startLine - scope.m_fnStartLine)
                    : (scope.m_fnStartLine - fn.m_startLine)
            };
            const bool nameMatch{
                fn.m_name == scope.m_functionName ||
                unqualifiedSymbolTail(fn.m_name) == targetShort
            };

            const uint32_t scoreDist{ lineDiff + (nameMatch ? 0U : 1000U) };
            const uint32_t span{
                (fn.m_endLine >= fn.m_startLine) ? (fn.m_endLine - fn.m_startLine) : UINT32_MAX
            };

            if(!best || scoreDist < bestDistance || (scoreDist == bestDistance && span < bestSpan))
            {
                best = &fn;
                bestDistance = scoreDist;
                bestSpan = span;
            }
        }
        return best;
    }

    std::string formatClassDefinitionsOutline(const std::string_view className, const FileSymbols& fileSyms)
    {
        if(className.empty()) return {};

        std::ostringstream out{};
        out << "type " << className;

        bool firstBase{ true };
        for (const InheritanceEdge& edge : fileSyms.m_inheritance)
        {
            if(edge.m_derivedType != className || edge.m_baseType.empty()) continue;

            out << (firstBase ? " : " : ", ") << edge.m_baseType;
            firstBase = false;
        }
        out << " {\n";

        for (const IndexedSymbol& sym : fileSyms.m_symbols)
        {
            if(sym.m_ownerType != className) continue;

            out << "  L" << sym.m_lineNumber << ": ";
            if(!sym.m_signature.empty())
            {
                out << sym.m_signature << ";\n";
            }
            else if(!sym.m_returnType.empty())
            {
                out << sym.m_returnType << " " << sym.m_name << ";\n";
            }
            else
            {
                out << sym.m_name << ";\n";
            }
        }
        out << "}";

        return out.str();
    }

    std::string formatFileDefinitionsOutline(const FileSymbols& fileSyms)
    {
        std::ostringstream out{};
        if(!fileSyms.m_imports.empty())
        {
            out << "imports: ";
            const size_t limit{ std::min<size_t>(fileSyms.m_imports.size(), 16ULL) };
            for(size_t i{ 0ULL }; i < limit; ++i)
            {
                if(i > 0ULL) out << ", ";

                out << fileSyms.m_imports[i];
            }
            if(fileSyms.m_imports.size() > limit)
            {
                out << " (+" << (fileSyms.m_imports.size() - limit) << " more)";
            }

            out << "\n";
        }

        for (const IndexedSymbol& sym : fileSyms.m_symbols)
        {
            out << "L" << sym.m_lineNumber << " ";
            if(!sym.m_ownerType.empty())
            {
                out << sym.m_ownerType << "::";
            }

            if(!sym.m_signature.empty())
            {
                out << sym.m_signature << ";\n";
            }
            else if(!sym.m_returnType.empty())
            {
                out << sym.m_name << " -> " << sym.m_returnType << ";\n";
            }
            else
            {
                out << sym.m_name << ";\n";
            }
        }
        return out.str();
    }

    std::string formatDirectCalleeSignatures(
        const std::span<const std::string> callees,
        const FileSymbols* liveSyms,
        const RepoSymbolIndex* index,
        const size_t maxCallees)
    {
        if(callees.empty()) return {};

        std::ostringstream out{};
        std::unordered_set<std::string> emitted{};
        size_t count{ 0ULL };

        for (const std::string& rawCallee : callees)
        {
            if(count >= maxCallees) break;

            const std::string shortName{ unqualifiedSymbolTail(rawCallee) };
            if(shortName.empty() || !emitted.insert(shortName).second) continue;

            bool matched{ false };
            if(liveSyms)
            {
                for (const IndexedSymbol& sym : liveSyms->m_symbols)
                {
                    if(sym.m_name == shortName && !sym.m_signature.empty())
                    {
                        out << "  - " << sym.m_signature << " (" << sym.m_filePath << ":" << sym.m_lineNumber << ")\n";
                        matched = true;
                        ++count;
                        break;
                    }
                }
            }

            if(!matched && index)
            {
                const std::vector<IndexedSymbol> defs{ index->getDefinitionsByName(shortName) };
                if(!defs.empty())
                {
                    const IndexedSymbol& best{ defs.front() };
                    const std::string& sig{ !best.m_signature.empty() ? best.m_signature : best.m_name };
                    out << "  - " << sig << " (" << best.m_filePath << ":" << best.m_lineNumber << ")\n";
                    ++count;
                }
            }
        }
        return out.str();
    }

    GraphRagPacket buildGraphRagContext(const GraphRagRequest& req)
    {
        GraphRagPacket pkt{};
        if(!req.m_contextConfig.m_enabled || req.m_source.empty())
        {
            return pkt;
        }

        const ResolvedCursorScope scope{
            resolveCursorScopeFromTree(req.m_tree, req.m_source, req.m_cursorOffset)
        };
        pkt.m_scope = scope.m_scope;

        if(scope.m_scope == ContextScope::Function) pkt.m_scopeName = scope.m_functionName;
        else if(scope.m_scope == ContextScope::ClassOrType) pkt.m_scopeName = scope.m_enclosingTypeName;
        else pkt.m_scopeName = std::string{ req.m_filePath };

        FileSymbols extractedFallback{};
        const FileSymbols* symsPtr{ req.m_liveFileSymbols };
        if(!symsPtr && req.m_tree)
        {
            extractedFallback = extractSymbolsFromTree(req.m_tree, req.m_source, req.m_language, req.m_filePath);
            symsPtr = &extractedFallback;
        }

        const FunctionMetrics* activeFnMetrics{
            req.m_fileMetrics
                ? matchExactFunctionMetrics(scope, req.m_fileMetrics->m_functions)
                : nullptr
        };

        std::vector<std::string> sections{};
        sections.reserve(5ULL);

        {
            std::ostringstream hdr{};
            hdr << "[SPECTRE CONTEXT | file=" << (req.m_filePath.empty() ? "[buffer]" : req.m_filePath)
                << " | line=" << scope.m_cursorLine
                << " | scope=" << formatContextScopeLabel(scope.m_scope);

            if(!pkt.m_scopeName.empty()) hdr << ":" << pkt.m_scopeName;

            hdr << "]";
            sections.push_back(hdr.str());
        }

        if(req.m_contextConfig.m_includeAst)
        {
            if(scope.m_scope == ContextScope::Function && scope.m_fnEndByte > scope.m_fnStartByte)
            {
                std::ostringstream fnSec{};
                fnSec << "[ACTIVE FUNCTION IMPLEMENTATION | L" << scope.m_fnStartLine
                      << "-L" << scope.m_fnEndLine << "]\n"
                      << req.m_source.substr(scope.m_fnStartByte, scope.m_fnEndByte - scope.m_fnStartByte);

                sections.push_back(fnSec.str());

                if(!scope.m_enclosingTypeName.empty() && symsPtr)
                {
                    const std::string clsOutline{ formatClassDefinitionsOutline(scope.m_enclosingTypeName, *symsPtr) };
                    if(!clsOutline.empty())
                    {
                        sections.push_back("[ENCLOSING TYPE DEFINITIONS]\n" + clsOutline);
                    }
                }

                if(activeFnMetrics && !activeFnMetrics->m_callees.empty())
                {
                    const std::string calleeSigs{
                        formatDirectCalleeSignatures(activeFnMetrics->m_callees, symsPtr, req.m_symbolIndex)
                    };
                    if(!calleeSigs.empty())
                    {
                        sections.push_back("[DIRECT CALLEE SIGNATURES]\n" + calleeSigs);
                    }
                }
            }
            else if(scope.m_scope == ContextScope::ClassOrType && symsPtr)
            {
                const std::string clsDefs{ formatClassDefinitionsOutline(scope.m_enclosingTypeName, *symsPtr) };
                if(!clsDefs.empty())
                {
                    sections.push_back("[CLASS DEFINITIONS]\n" + clsDefs);
                }
            }
            else if(symsPtr)
            {
                const std::string fileDefs{ formatFileDefinitionsOutline(*symsPtr) };
                if(!fileDefs.empty())
                {
                    sections.push_back("[FILE DEFINITIONS]\n" + fileDefs);
                }
            }
        }

        if(req.m_fileMetrics)
        {
            std::ostringstream meta{};
            bool hasMeta{ false };

            if(req.m_contextConfig.m_includeCodeComplexity)
            {
                if(activeFnMetrics)
                {
                    meta << "function_complexity=" << activeFnMetrics->m_cyclomaticComplexity << " ";
                }

                meta << "file_complexity=" << req.m_fileMetrics->m_totalComplexity << " ";
                hasMeta = true;
            }

            if(req.m_contextConfig.m_includeDuplicateCode)
            {
                meta << "file_duplication=" << std::fixed << std::setprecision(1)
                     << req.m_fileMetrics->m_duplicationPercent << "% ";
                hasMeta = true;
            }

            if(req.m_contextConfig.m_includeFunctionDepth && activeFnMetrics)
            {
                meta << "\nmax_call_depth=" << formatCallDepth(activeFnMetrics->m_maxCallDepth);
                if(activeFnMetrics->m_callDepthTrace.size() >= 2ULL)
                {
                    meta << " | longest_trace: ";
                    for(size_t i{ 0ULL }; i < activeFnMetrics->m_callDepthTrace.size(); ++i)
                    {
                        if(i > 0ULL) meta << " -> ";

                        meta << activeFnMetrics->m_callDepthTrace[i];
                    }
                }

                hasMeta = true;
            }

            const std::string_view fnShort{ unqualifiedSymbolTail(scope.m_functionName) };
            for (const GraphRagViolation& v : req.m_fileMetrics->m_violations)
            {
                if(!req.m_contextConfig.isViolationEnabled(v.m_kind)) continue;

                if(scope.m_scope == ContextScope::Function
                    && !v.m_functionName.empty()
                    && v.m_functionName != scope.m_functionName
                    && unqualifiedSymbolTail(v.m_functionName) != fnShort)
                {
                    continue;
                }

                meta << "\nviolation [" << formatViolationKindLabel(v.m_kind) << "] L"
                     << v.m_line << ": " << v.m_message;
                hasMeta = true;
            }

            if(hasMeta)
            {
                sections.push_back("[STATIC ANALYSIS]\n" + meta.str());
            }
        }

        const size_t maxBytes{ static_cast<size_t>(std::max(128U, req.m_maxTokens)) * 4ULL };
        std::string assembled{};
        for (const std::string& sec : sections)
        {
            if(sec.empty()) continue;

            const size_t sepBytes{ assembled.empty() ? 0ULL : 2ULL };
            if((assembled.size() + sepBytes + sec.size()) > maxBytes)
            {
                pkt.m_truncated = true;
                const size_t avail{ (maxBytes > (assembled.size() + sepBytes)) ? (maxBytes - assembled.size() - sepBytes) : 0ULL };
                if(avail > 32ULL)
                {
                    if(!assembled.empty()) assembled += "\n\n";

                    assembled.append(sec.data(), avail - 14ULL);
                    assembled += "\n...[truncated]";
                }

                break;
            }

            if(!assembled.empty()) assembled += "\n\n";

            assembled += sec;
        }

        pkt.m_estimatedTokens = estimatePromptTokens(assembled);
        pkt.m_promptBlock = std::move(assembled);
        return pkt;
    }
}