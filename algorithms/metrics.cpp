#include "algorithms/metrics.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>

namespace rogue
{
    namespace
    {
        constexpr uint8_t kLineCode{ 1U << 0U };
        constexpr uint8_t kLineComment{ 1U << 1U };
        constexpr uint8_t kLineStyle{ 1U << 2U };

        constexpr uint64_t kHashBasis{ 14695981039346656037ULL };
        constexpr uint64_t kHashPrime{ 1099511628211ULL };
        constexpr uint64_t kRollingBase{ 0x9E3779B185EBCA87ULL }; // Odd for bijection mod 2^64

        [[nodiscard]] constexpr uint64_t fnv1a(const std::string_view sv, uint64_t seed = kHashBasis) noexcept
        {
            for (const char c : sv)
            {
                seed ^= static_cast<uint8_t>(c);
                seed *= kHashPrime;
            }
            return seed;
        }

        constexpr uint64_t kTokId{ fnv1a("$ID") };
        constexpr uint64_t kTokStr{ fnv1a("$STR") };
        constexpr uint64_t kTokNum{ fnv1a("$NUM") };
        constexpr uint64_t kTokBool{ fnv1a("$BOOL") };
        constexpr uint64_t kTokCallEnter{ fnv1a("$CALL(") };
        constexpr uint64_t kTokCallExit{ fnv1a("$CALL)") };
        constexpr uint64_t kTokBlockExit{ fnv1a("$END") };

        template <size_t N>
        [[nodiscard]] constexpr bool inList(const std::string_view target, const std::array<std::string_view, N>& list) noexcept
        {
            for (const std::string_view item : list)
            {
                if (item == target) return true;
            }
            return false;
        }

        [[nodiscard]] bool isCommentNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 3> kKinds{{
                "comment", "line_comment", "block_comment"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isImportNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 5> kKinds{{
                "preproc_include", "import_statement", "import_from_statement",
                "using_declaration", "package_clause"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isFunctionNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 6> kKinds{{
                "function_definition", "method_definition", "function_declaration",
                "function_item", "lambda_expression", "arrow_function"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isBranchNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 14> kKinds{{
                "if_statement", "elif_clause", "for_statement", "for_range_loop",
                "while_statement", "do_statement", "case_statement", "catch_clause",
                "except_clause", "conditional_expression", "conditional_operator",
                "match_arm", "case_clause", "list_comprehension"
            }};
            return inList(kind, kKinds);
        }

        // Plain 'else' counts as +1; 'else if' is skipped here because its nested if_statement already counts as +1
        [[nodiscard]] bool isPlainElseClause(const TSNode node, const std::string_view kind) noexcept
        {
            if (kind != "else_clause") return false;
            if (ts_node_named_child_count(node) > 0U)
            {
                const std::string_view childKind{ ts_node_type(ts_node_named_child(node, 0U)) };
                if (childKind == "if_statement" || childKind == "if_expression")
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool isStatementNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 15> kKinds{{
                "declaration", "field_declaration", "expression_statement",
                "return_statement", "break_statement", "continue_statement",
                "throw_statement", "raise_statement", "assert_statement",
                "assignment", "augmented_assignment", "if_statement",
                "for_statement", "for_range_loop", "while_statement"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isCallNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 3> kKinds{{
                "call_expression", "call", "method_invocation"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isIdentifierNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 6> kKinds{{
                "identifier", "field_identifier", "type_identifier",
                "namespace_identifier", "property_identifier", "shorthand_field_identifier"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isStringNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 6> kKinds{{
                "string_literal", "raw_string_literal", "char_literal",
                "string", "concatenated_string", "template_string"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isNumberNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 4> kKinds{{
                "number_literal", "integer", "float", "number"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isBoolOrNullNode(const std::string_view kind) noexcept
        {
            static constexpr std::array<std::string_view, 5> kKinds{{
                "true", "false", "null", "nullptr", "none"
            }};
            return inList(kind, kKinds);
        }

        [[nodiscard]] bool isPureStylePunctuation(const std::string_view text) noexcept
        {
            if (text.empty()) return true;
            for (const char c : text)
            {
                if (c != '{' && c != '}' && c != '(' && c != ')' &&
                    c != '[' && c != ']' && c != ';' && c != ',' && c != ':')
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string_view nodeSlice(const TSNode node, const std::string_view source) noexcept
        {
            const uint32_t start{ ts_node_start_byte(node) };
            const uint32_t end{ ts_node_end_byte(node) };
            if (start >= end || end > source.size()) return {};
            return source.substr(start, end - start);
        }

        [[nodiscard]] std::string extractFunctionName(const TSNode fnNode, const std::string_view source)
        {
            if (const TSNode nameNode{ ts_node_child_by_field_name(fnNode, "name", 4U) }; !ts_node_is_null(nameNode))
            {
                return std::string{ nodeSlice(nameNode, source) };
            }
            // C/C++: function_definition -> declarator (function_declarator) -> declarator (identifier / qualified_identifier)
            TSNode decl{ ts_node_child_by_field_name(fnNode, "declarator", 10U) };
            for (int depth{ 0 }; depth < 4 && !ts_node_is_null(decl); ++depth)
            {
                const std::string_view kind{ ts_node_type(decl) };
                if (kind == "identifier" || kind == "field_identifier" || kind == "qualified_identifier")
                {
                    return std::string{ nodeSlice(decl, source) };
                }
                decl = ts_node_child_by_field_name(decl, "declarator", 10U);
            }
            return "<anonymous>";
        }

        [[nodiscard]] std::string_view extractCalleeName(const TSNode callNode, const std::string_view source) noexcept
        {
            const TSNode fn{ ts_node_child_by_field_name(callNode, "function", 8U) };
            if (ts_node_is_null(fn)) return {};
            const std::string_view kind{ ts_node_type(fn) };
            if (kind == "field_expression" || kind == "attribute")
            {
                const TSNode field{ ts_node_child_by_field_name(fn, "field", 5U) };
                if (!ts_node_is_null(field)) return nodeSlice(field, source);
                const TSNode attr{ ts_node_child_by_field_name(fn, "attribute", 9U) };
                if (!ts_node_is_null(attr)) return nodeSlice(attr, source);
            }
            return nodeSlice(fn, source);
        }

        [[nodiscard]] std::string_view unqualifiedName(const std::string_view name) noexcept
        {
            const size_t sep{ name.rfind("::") };
            if (sep != std::string_view::npos && (sep + 2ULL) < name.size())
            {
                return name.substr(sep + 2ULL);
            }
            const size_t dot{ name.rfind('.') };
            if (dot != std::string_view::npos && (dot + 1ULL) < name.size())
            {
                return name.substr(dot + 1ULL);
            }
            return name;
        }

        [[nodiscard]] std::string_view scopePrefix(const std::string_view name) noexcept
        {
            const size_t sep{ name.rfind("::") };
            if (sep != std::string_view::npos)
            {
                return name.substr(0ULL, sep);
            }
            return {};
        }

        [[nodiscard]] uint64_t powRollingBase(const size_t exp) noexcept
        {
            uint64_t result{ 1ULL };
            uint64_t base{ kRollingBase };
            size_t e{ exp };
            while (e > 0ULL)
            {
                if (e & 1ULL) result *= base;
                base *= base;
                e >>= 1ULL;
            }
            return result;
        }

        [[nodiscard]] std::unordered_set<size_t> collectReachable(
            const size_t start,
            const std::vector<std::vector<size_t>>& adj)
        {
            std::unordered_set<size_t> visited{};
            std::vector<size_t> stack{ start };
            while (!stack.empty())
            {
                const size_t cur{ stack.back() };
                stack.pop_back();
                if (!visited.insert(cur).second) continue;
                for (const size_t next : adj[cur])
                {
                    if (!visited.contains(next)) stack.push_back(next);
                }
            }
            return visited;
        }
        
        [[nodiscard]] std::string repeatUtf8Dash(const size_t count)
        {
            std::string out{};
            out.reserve(count * 3ULL);
            for (size_t i{ 0ULL }; i < count; ++i)
            {
                out += "─";
            }
            return out;
        }

        // Renders a 3-line rounded UTF-8 diamond diagram.
        // Pass an empty bottomBranch for a direct bypass (Directed Diamond: A -> B -> C and A -> C).
        [[nodiscard]] std::string formatDiamondDiagram(
            const std::string_view root,
            const std::string_view topBranch,
            const std::string_view bottomBranch,
            const std::string_view sink)
        {
            const std::string rootLbl{ std::string{ root } + "()" };
            const std::string topLbl{ std::string{ topBranch } + "()" };
            const std::string botLbl{ bottomBranch.empty() ? std::string{} : (std::string{ bottomBranch } + "()") };
            const std::string sinkLbl{ std::string{ sink } + "()" };

            const size_t maxBranchLen{ std::max(topLbl.size(), botLbl.size()) };
            // Inner width between ╭/╰ and ╮/╯: "── " (3) + branch + " ──" (3)
            const size_t innerWidth{ maxBranchLen + 6ULL };
            const std::string indent(rootLbl.size() + 3ULL, ' ');

            const size_t topRightDashes{ innerWidth - 4ULL - topLbl.size() };
            const std::string topLine{
                indent + "╭── " + topLbl + " " + repeatUtf8Dash(topRightDashes) + "╮\n"
            };

            const std::string midLine{
                rootLbl + " ──┤" + std::string(innerWidth, ' ') + "├──▶ " + sinkLbl + "\n"
            };

            std::string botLine{};
            if (botLbl.empty())
            {
                botLine = indent + "╰" + repeatUtf8Dash(innerWidth) + "╯";
            }
            else
            {
                const size_t botRightDashes{ innerWidth - 4ULL - botLbl.size() };
                botLine = indent + "╰── " + botLbl + " " + repeatUtf8Dash(botRightDashes) + "╯";
            }

            return topLine + midLine + botLine;
        }

        void computeCallGraphAndViolations(RepoAnalysisResult& repo, const AnalysisConfig& config)
        {
            struct FnNodeRef
            {
                size_t m_fileIdx{ 0ULL };
                size_t m_fnIdx{ 0ULL };
            };

            std::vector<FnNodeRef> nodes{};
            for (size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
            {
                for (size_t fnIdx{ 0ULL }; fnIdx < repo.m_files[fIdx].m_functions.size(); ++fnIdx)
                {
                    nodes.push_back(FnNodeRef{ fIdx, fnIdx });
                }
            }

            const size_t n{ nodes.size() };
            if (n == 0ULL) return;

            auto nodeFn = [&](const size_t id) -> const FunctionMetrics&
            {
                return repo.m_files[nodes[id].m_fileIdx].m_functions[nodes[id].m_fnIdx];
            };
            auto nodeFilePath = [&](const size_t id) -> const std::string&
            {
                return repo.m_files[nodes[id].m_fileIdx].m_filePath;
            };
            auto nodeName = [&](const size_t id) -> const std::string&
            {
                return nodeFn(id).m_name;
            };

            std::unordered_map<std::string_view, std::vector<size_t>> byFullName{};
            std::unordered_map<std::string_view, std::vector<size_t>> byShortName{};
            byFullName.reserve(n);
            byShortName.reserve(n);

            for (size_t id{ 0ULL }; id < n; ++id)
            {
                const std::string& name{ nodeName(id) };
                if (name.empty() || name == "<anonymous>") continue;
                byFullName[name].push_back(id);
                byShortName[unqualifiedName(name)].push_back(id);
            }

            // Build internal-only adjacency list and per-edge call multiplicity
            std::vector<std::vector<size_t>> adj(n);
            std::vector<std::unordered_map<size_t, size_t>> callCounts(n);
            std::vector<size_t> inDegree(n, 0ULL);

            auto addFilteredTargets = [&](const size_t callerId,
                                          const std::vector<size_t>& candidates,
                                          const uint16_t argCount,
                                          const bool isExternalMember,
                                          const bool requireUnique) -> bool
            {
                std::vector<size_t> matched{};
                matched.reserve(candidates.size());
                for (const size_t targetId : candidates)
                {
                    if (isExternalMember && targetId == callerId) continue;
                    const FunctionMetrics& targetFn{ nodeFn(targetId) };
                    if (targetFn.m_paramCount == argCount)
                    {
                        matched.push_back(targetId);
                    }
                }

                // Fallback to arity-agnostic match only for single-candidate non-member calls (e.g., default args)
                if (matched.empty() && !isExternalMember && candidates.size() == 1ULL)
                {
                    matched.push_back(candidates[0]);
                }

                if (matched.empty()) return false;
                if (requireUnique && matched.size() > 1ULL) return false;

                for (const size_t targetId : matched)
                {
                    if (targetId != callerId)
                    {
                        if (++callCounts[callerId][targetId] == 1ULL)
                        {
                            adj[callerId].push_back(targetId);
                            ++inDegree[targetId];
                        }
                    }
                }
                return true;
            };

            for (size_t callerId{ 0ULL }; callerId < n; ++callerId)
            {
                const size_t callerFileIdx{ nodes[callerId].m_fileIdx };
                const FunctionMetrics& callerFn{ nodeFn(callerId) };
                const std::string_view callerScope{ scopePrefix(callerFn.m_name) };

                for (const CallSite& site : callerFn.m_callSites)
                {
                    if (site.m_callee.empty()) continue;

                    // External member call (obj.foo() / ptr->foo()):
                    // Resolve strictly via inferred receiver type against repo-defined methods.
                    if (site.m_isExternalMemberCall)
                    {
                        if (site.m_receiverType.empty()) continue;

                        const std::string_view shortCallee{ unqualifiedName(site.m_callee) };
                        const std::string cppQualified{ site.m_receiverType + "::" + std::string{ shortCallee } };
                        if (const auto it{ byFullName.find(cppQualified) }; it != byFullName.end())
                        {
                            addFilteredTargets(callerId, it->second, site.m_argCount, true, false);
                            continue;
                        }

                        const std::string dotQualified{ site.m_receiverType + "." + std::string{ shortCallee } };
                        if (const auto it{ byFullName.find(dotQualified) }; it != byFullName.end())
                        {
                            addFilteredTargets(callerId, it->second, site.m_argCount, true, false);
                        }
                        continue;
                    }

                    // 1. Exact full-name match (e.g., Foo::bar() or free function)
                    if (const auto it{ byFullName.find(site.m_callee) }; it != byFullName.end())
                    {
                        if (addFilteredTargets(callerId, it->second, site.m_argCount, false, false)) continue;
                    }

                    // 2. Same-scope sibling/self call (e.g., Foo::bar calling baz() or this->baz())
                    if (!callerScope.empty() && site.m_callee.find("::") == std::string::npos)
                    {
                        const std::string scoped{ std::string{ callerScope } + "::" + site.m_callee };
                        if (const auto it{ byFullName.find(scoped) }; it != byFullName.end())
                        {
                            if (addFilteredTargets(callerId, it->second, site.m_argCount, false, false)) continue;
                        }
                    }

                    // 3. Unqualified free-function call match
                    const std::string_view shortCallee{ unqualifiedName(site.m_callee) };
                    if (const auto it{ byShortName.find(shortCallee) }; it != byShortName.end())
                    {
                        std::vector<size_t> sameFile{};
                        for (const size_t targetId : it->second)
                        {
                            if (nodes[targetId].m_fileIdx == callerFileIdx) sameFile.push_back(targetId);
                        }
                        if (!sameFile.empty() &&
                            addFilteredTargets(callerId, sameFile, site.m_argCount, false, false))
                        {
                            continue;
                        }

                        addFilteredTargets(callerId, it->second, site.m_argCount, false, false);
                    }
                }
            }

            // --- Part A: Iterative Tarjan's SCC & Longest Simple Call Depth ---
            constexpr size_t kUnvisited{ std::numeric_limits<size_t>::max() };
            std::vector<size_t> disc(n, kUnvisited);
            std::vector<size_t> low(n, 0ULL);
            std::vector<bool> onStack(n, false);
            std::vector<size_t> tarjanStack{};
            tarjanStack.reserve(n);

            std::vector<size_t> nodeToScc(n, kUnvisited);
            std::vector<std::vector<size_t>> sccs{};
            size_t nextDisc{ 0ULL };

            struct Frame
            {
                size_t m_node{ 0ULL };
                size_t m_edgeIdx{ 0ULL };
            };
            std::vector<Frame> callStack{};

            for (size_t start{ 0ULL }; start < n; ++start)
            {
                if (disc[start] != kUnvisited) continue;

                disc[start] = low[start] = nextDisc++;
                onStack[start] = true;
                tarjanStack.push_back(start);
                callStack.push_back(Frame{ start, 0ULL });

                while (!callStack.empty())
                {
                    Frame& top{ callStack.back() };
                    const size_t u{ top.m_node };

                    if (top.m_edgeIdx < adj[u].size())
                    {
                        const size_t v{ adj[u][top.m_edgeIdx++] };
                        if (disc[v] == kUnvisited)
                        {
                            disc[v] = low[v] = nextDisc++;
                            onStack[v] = true;
                            tarjanStack.push_back(v);
                            callStack.push_back(Frame{ v, 0ULL });
                        }
                        else if (onStack[v])
                        {
                            low[u] = std::min(low[u], disc[v]);
                        }
                    }
                    else
                    {
                        if (low[u] == disc[u])
                        {
                            const size_t sccId{ sccs.size() };
                            std::vector<size_t> comp{};
                            for (;;)
                            {
                                const size_t w{ tarjanStack.back() };
                                tarjanStack.pop_back();
                                onStack[w] = false;
                                nodeToScc[w] = sccId;
                                comp.push_back(w);
                                if (w == u) break;
                            }
                            sccs.push_back(std::move(comp));
                        }

                        callStack.pop_back();
                        if (!callStack.empty())
                        {
                            const size_t parent{ callStack.back().m_node };
                            low[parent] = std::min(low[parent], low[u]);
                        }
                    }
                }
            }

            std::vector<uint32_t> bestDepth(n, 0U);
            std::vector<std::vector<size_t>> bestTrace(n);
            for (size_t id{ 0ULL }; id < n; ++id)
            {
                bestTrace[id] = { id };
            }

            std::vector<bool> visitedInPath(n, false);
            constexpr size_t kMaxIntraSccSteps{ 4096ULL };

            const size_t sccCount{ sccs.size() };
            for (size_t idx{ sccCount }; idx > 0ULL; --idx)
            {
                const size_t c{ idx - 1ULL };
                const std::vector<size_t>& comp{ sccs[c] };

                if (comp.size() > 1ULL)
                {
                    std::vector<uint32_t> entryDepth{};
                    std::vector<std::vector<size_t>> entryTrace{};
                    entryDepth.reserve(comp.size());
                    entryTrace.reserve(comp.size());
                    for (const size_t u : comp)
                    {
                        entryDepth.push_back(bestDepth[u]);
                        entryTrace.push_back(bestTrace[u]);
                    }

                    for (size_t eIdx{ 0ULL }; eIdx < comp.size(); ++eIdx)
                    {
                        const size_t startNode{ comp[eIdx] };
                        std::vector<size_t> curTrace{ entryTrace[eIdx] };
                        const uint32_t baseDepth{ entryDepth[eIdx] };

                        for (const size_t prior : curTrace)
                        {
                            visitedInPath[prior] = true;
                        }

                        struct DfsStep
                        {
                            size_t m_node{ 0ULL };
                            size_t m_edgeIdx{ 0ULL };
                        };
                        std::vector<DfsStep> dfsStack{ DfsStep{ startNode, 0ULL } };
                        size_t steps{ 0ULL };

                        while (!dfsStack.empty() && steps < kMaxIntraSccSteps)
                        {
                            DfsStep& cur{ dfsStack.back() };
                            const size_t u{ cur.m_node };

                            if (cur.m_edgeIdx < adj[u].size())
                            {
                                const size_t v{ adj[u][cur.m_edgeIdx++] };
                                if (nodeToScc[v] != c || visitedInPath[v]) continue;

                                ++steps;
                                visitedInPath[v] = true;
                                curTrace.push_back(v);

                                const uint32_t candDepth{
                                    baseDepth + static_cast<uint32_t>(dfsStack.size())
                                };
                                if (candDepth > bestDepth[v])
                                {
                                    bestDepth[v] = candDepth;
                                    bestTrace[v] = curTrace;
                                }

                                dfsStack.push_back(DfsStep{ v, 0ULL });
                            }
                            else
                            {
                                dfsStack.pop_back();
                                if (!dfsStack.empty())
                                {
                                    const size_t popped{ curTrace.back() };
                                    curTrace.pop_back();
                                    visitedInPath[popped] = false;
                                }
                            }
                        }

                        for (const size_t remaining : curTrace)
                        {
                            visitedInPath[remaining] = false;
                        }
                    }
                }

                for (const size_t u : comp)
                {
                    const uint32_t candDepth{ bestDepth[u] + 1U };
                    for (const size_t v : adj[u])
                    {
                        const size_t targetScc{ nodeToScc[v] };
                        if (targetScc == c) continue;

                        if (candDepth > bestDepth[v])
                        {
                            bestDepth[v] = candDepth;
                            bestTrace[v] = bestTrace[u];
                            bestTrace[v].push_back(v);
                        }
                    }
                }
            }

            uint32_t repoMaxDepth{ 0U };
            for (size_t id{ 0ULL }; id < n; ++id)
            {
                const uint32_t depth{ bestDepth[id] };
                FunctionMetrics& fn{ repo.m_files[nodes[id].m_fileIdx].m_functions[nodes[id].m_fnIdx] };
                fn.m_maxCallDepth = depth;
                if (depth > repoMaxDepth) repoMaxDepth = depth;

                fn.m_callDepthTrace.clear();
                fn.m_callDepthTrace.reserve(bestTrace[id].size());
                for (const size_t stepId : bestTrace[id])
                {
                    fn.m_callDepthTrace.push_back(nodeName(stepId));
                }
            }
            repo.m_maxCallDepth = repoMaxDepth;

            // --- Part B: Architectural & Call-Graph Violation Detection ---
            repo.m_violations.clear();

            // 1. Short Functions (3-4 lines)
            for (size_t u{ 0ULL }; u < n; ++u)
            {
                const FunctionMetrics& fn{ nodeFn(u) };
                if (fn.m_name == "<anonymous>" || fn.m_endLine < fn.m_startLine) continue;

                const uint32_t spanLines{ (fn.m_endLine - fn.m_startLine) + 1U };
                if (spanLines >= config.m_shortFuncMinLines && spanLines <= config.m_shortFuncMaxLines)
                {
                    repo.m_violations.push_back(AnalysisViolation{
                        ViolationKind::ShortFunction,
                        nodeFilePath(u),
                        fn.m_name,
                        fn.m_startLine,
                        "Short fn (" + std::to_string(spanLines) + "L): " + fn.m_name,
                        "Violation: Cognitive load of jumping to a " + std::to_string(spanLines)
                            + "-line function outweighs deduplication."
                    });
                }
            }

            // 2. Directed Diamonds (A -> B -> C and A -> C) & Duplicate Calls (A -> D repeated, or A -> B -> D & A -> C -> D)
            for (size_t a{ 0ULL }; a < n; ++a)
            {
                const FunctionMetrics& fnA{ nodeFn(a) };
                const std::string& fileA{ nodeFilePath(a) };

                // 2a. Repeated direct calls: A -> D, A -> D
                for (const auto& [d, count] : callCounts[a])
                {
                    if (count < 2ULL) continue;
                    repo.m_violations.push_back(AnalysisViolation{
                        ViolationKind::DuplicateCall,
                        fileA,
                        fnA.m_name,
                        fnA.m_startLine,
                        "Duplicate call: " + fnA.m_name + " -> " + nodeName(d) + " (x" + std::to_string(count) + ")",
                        "Violation: Duplicate work. " + fnA.m_name + " calls " + nodeName(d)
                            + " " + std::to_string(count) + " times; likely can be done once and cached."
                    });
                }

                const auto& directCallees{ adj[a] };
                if (directCallees.size() < 2ULL) continue;

                std::unordered_set<size_t> directSet(directCallees.begin(), directCallees.end());
                std::unordered_map<size_t, std::vector<size_t>> sinkBranches{};

                for (const size_t b : directCallees)
                {
                    const std::unordered_set<size_t> reachable{ collectReachable(b, adj) };
                    for (const size_t target : reachable)
                    {
                        if (target == a) continue;
                        sinkBranches[target].push_back(b);

                        // 2b. Directed Diamond: A -> B -> ... -> C and A -> C
                        if (target != b && directSet.contains(target))
                        {
                            const std::string diagram{
                                formatDiamondDiagram(fnA.m_name, nodeName(b), {}, nodeName(target))
                            };
                            repo.m_violations.push_back(AnalysisViolation{
                                ViolationKind::DirectedDiamond,
                                fileA,
                                fnA.m_name,
                                fnA.m_startLine,
                                "Diamond: " + fnA.m_name + " -> " + nodeName(b) + " -> " + nodeName(target),
                                diagram + "\n\n"
                                    + "Violation: Blurring access. " + fnA.m_name + " calls " + nodeName(target)
                                    + " both directly and through " + nodeName(b)
                                    + ". Either default directly to " + nodeName(target)
                                    + " or drive solely through " + nodeName(b) + "."
                            });
                        }
                    }
                }

                // 2c. Reconvergent Duplicate Calls: A -> B -> ... -> D and A -> C -> ... -> D
                for (const auto& [d, branches] : sinkBranches)
                {
                    if (branches.size() < 2ULL || directSet.contains(d)) continue;
                    const std::string diagram{
                        formatDiamondDiagram(fnA.m_name, nodeName(branches[0]), nodeName(branches[1]), nodeName(d))
                    };
                    repo.m_violations.push_back(AnalysisViolation{
                        ViolationKind::DuplicateCall,
                        fileA,
                        fnA.m_name,
                        fnA.m_startLine,
                        "Duplicate call: " + fnA.m_name + " -> {" + nodeName(branches[0])
                            + ", " + nodeName(branches[1]) + "} -> " + nodeName(d),
                        diagram + "\n\n"
                            + "Violation: Duplicate work. " + nodeName(d) + " is invoked via both "
                            + nodeName(branches[0]) + " and " + nodeName(branches[1])
                            + " from " + fnA.m_name + "; likely can be done once and cached."
                    });
                }
            }

            // 3. Pure Linear Call Chains (A -> B -> C where B has in-degree 1 and out-degree 1)
            std::unordered_set<size_t> visitedChainNodes{};
            for (size_t a{ 0ULL }; a < n; ++a)
            {
                for (const size_t b : adj[a])
                {
                    if (inDegree[b] != 1ULL || adj[b].size() != 1ULL) continue;
                    if (visitedChainNodes.contains(b)) continue;

                    std::vector<size_t> chain{ a, b };
                    size_t cur{ b };
                    while (adj[cur].size() == 1ULL)
                    {
                        const size_t next{ adj[cur][0] };
                        if (next == a || visitedChainNodes.contains(next)) break;
                        visitedChainNodes.insert(cur);
                        chain.push_back(next);
                        if (inDegree[next] != 1ULL) break;
                        cur = next;
                    }

                    if (chain.size() >= 3ULL)
                    {
                        std::string pathStr{};
                        for (size_t i{ 0ULL }; i < chain.size(); ++i)
                        {
                            if (i > 0ULL) pathStr += " -> ";
                            pathStr += nodeName(chain[i]);
                        }
                        repo.m_violations.push_back(AnalysisViolation{
                            ViolationKind::PureLinearChain,
                            nodeFilePath(a),
                            nodeName(a),
                            nodeFn(a).m_startLine,
                            "Linear chain: " + pathStr,
                            "Violation: Flat programs are easier to test and more robust. Consider flattening "
                                + pathStr + " into sequential calls from " + nodeName(a) + "."
                        });
                    }
                }
            }
        }

        [[nodiscard]] uint16_t countNamedNonCommentChildren(const TSNode listNode) noexcept
        {
            if (ts_node_is_null(listNode)) return 0U;
            uint16_t count{ 0U };
            const uint32_t n{ ts_node_named_child_count(listNode) };
            for (uint32_t i{ 0U }; i < n; ++i)
            {
                const TSNode child{ ts_node_named_child(listNode, i) };
                if (!isCommentNode(ts_node_type(child))) ++count;
            }
            return count;
        }

        [[nodiscard]] uint16_t extractParamCount(const TSNode fnNode, const std::string_view source) noexcept
        {
            TSNode params{ ts_node_child_by_field_name(fnNode, "parameters", 10U) };
            if (ts_node_is_null(params))
            {
                TSNode decl{ ts_node_child_by_field_name(fnNode, "declarator", 10U) };
                for (int depth{ 0 }; depth < 4 && !ts_node_is_null(decl); ++depth)
                {
                    params = ts_node_child_by_field_name(decl, "parameters", 10U);
                    if (!ts_node_is_null(params)) break;
                    decl = ts_node_child_by_field_name(decl, "declarator", 10U);
                }
            }
            if (ts_node_is_null(params)) return 0U;

            uint16_t count{ countNamedNonCommentChildren(params) };
            // Exclude implicit Python receiver parameter ('self' / 'cls')
            if (count > 0U)
            {
                const uint32_t n{ ts_node_named_child_count(params) };
                for (uint32_t i{ 0U }; i < n; ++i)
                {
                    const TSNode first{ ts_node_named_child(params, i) };
                    if (isCommentNode(ts_node_type(first))) continue;
                    const std::string_view firstText{ nodeSlice(first, source) };
                    if (firstText == "self" || firstText == "cls") --count;
                    break;
                }
            }
            return count;
        }

        [[nodiscard]] bool isExternalMemberCallNode(const TSNode callNode, const std::string_view source) noexcept
        {
            const TSNode fn{ ts_node_child_by_field_name(callNode, "function", 8U) };
            if (ts_node_is_null(fn)) return false;
            const std::string_view kind{ ts_node_type(fn) };
            if (kind != "field_expression" && kind != "attribute") return false;

            TSNode receiver{ ts_node_child_by_field_name(fn, "argument", 8U) };
            if (ts_node_is_null(receiver))
            {
                receiver = ts_node_child_by_field_name(fn, "object", 6U);
            }
            if (ts_node_is_null(receiver)) return true;

            const std::string_view recvText{ nodeSlice(receiver, source) };
            return recvText != "this" && recvText != "*this" && recvText != "self";
        }

        [[nodiscard]] bool hasNonOverlappingPair(const std::vector<CloneOccurrence>& occs) noexcept
        {
            if (occs.size() < 2ULL) return false;

            const std::string_view firstFile{ occs.front().m_filePath };
            for (size_t i{ 1ULL }; i < occs.size(); ++i)
            {
                if (occs[i].m_filePath != firstFile) return true;
            }

            // All occurrences are in the same file, ordered by m_tokenStart ascending
            return occs.back().m_tokenStart >= (occs.front().m_tokenStart + occs.front().m_tokenCount);
        }

        [[nodiscard]] TSNode extractBranchTokenNode(const TSNode node, const std::string_view kind) noexcept
        {
            const uint32_t childCount{ ts_node_child_count(node) };
            if (kind == "conditional_expression" || kind == "ternary_expression")
            {
                for (uint32_t i{ 0U }; i < childCount; ++i)
                {
                    const TSNode child{ ts_node_child(node, i) };
                    if (std::string_view{ ts_node_type(child) } == "?") return child;
                }
            }
            for (uint32_t i{ 0U }; i < childCount; ++i)
            {
                const TSNode child{ ts_node_child(node, i) };
                if (ts_node_child_count(child) == 0U) return child;
            }
            return node;
        }
        
        [[nodiscard]] std::string normalizeDeclaredType(std::string_view raw)
        {
            // Templated / generic types cannot be resolved to a concrete repo class
            if (raw.find('<') != std::string_view::npos || raw.find('[') != std::string_view::npos)
            {
                return {};
            }

            auto trim = [](std::string_view sv) noexcept -> std::string_view
            {
                while (!sv.empty() && (std::isspace(static_cast<unsigned char>(sv.front())) ||
                                       sv.front() == '*' || sv.front() == '&'))
                {
                    sv.remove_prefix(1ULL);
                }
                while (!sv.empty() && (std::isspace(static_cast<unsigned char>(sv.back())) ||
                                       sv.back() == '*' || sv.back() == '&'))
                {
                    sv.remove_suffix(1ULL);
                }
                return sv;
            };

            raw = trim(raw);
            if (raw.starts_with("const ")) raw = trim(raw.substr(6ULL));
            if (raw.starts_with("static ")) raw = trim(raw.substr(7ULL));
            if (raw.starts_with("mut ")) raw = trim(raw.substr(4ULL));

            if (raw.empty() || raw == "auto" || raw == "var" || raw == "let" || raw == "any")
            {
                return {};
            }

            // Strip namespace/module prefix so "ns::MyClass" or "mod.MyClass" matches "MyClass"
            return std::string{ unqualifiedName(raw) };
        }

        [[nodiscard]] std::string_view extractDeclaredVarName(TSNode declNode, const std::string_view source) noexcept
        {
            for (int depth{ 0 }; depth < 5 && !ts_node_is_null(declNode); ++depth)
            {
                const std::string_view kind{ ts_node_type(declNode) };
                if (kind == "identifier" || kind == "field_identifier")
                {
                    return nodeSlice(declNode, source);
                }
                TSNode inner{ ts_node_child_by_field_name(declNode, "declarator", 10U) };
                if (ts_node_is_null(inner) && ts_node_named_child_count(declNode) > 0U)
                {
                    inner = ts_node_named_child(declNode, 0U);
                }
                if (ts_node_is_null(inner)) break;
                declNode = inner;
            }
            return {};
        }

        void recordDeclaredVarType(
            const TSNode node,
            const std::string_view source,
            std::unordered_map<std::string, std::string>& varTypes)
        {
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            const TSNode declNode{ ts_node_child_by_field_name(node, "declarator", 10U) };
            if (ts_node_is_null(typeNode) || ts_node_is_null(declNode)) return;

            std::string typeName{ normalizeDeclaredType(nodeSlice(typeNode, source)) };
            if (typeName.empty()) return;

            const std::string_view varName{ extractDeclaredVarName(declNode, source) };
            if (!varName.empty())
            {
                varTypes[std::string{ varName }] = std::move(typeName);
            }
        }

        [[nodiscard]] std::string_view extractReceiverIdentifier(const TSNode callNode, const std::string_view source) noexcept
        {
            const TSNode fn{ ts_node_child_by_field_name(callNode, "function", 8U) };
            if (ts_node_is_null(fn)) return {};
            const std::string_view kind{ ts_node_type(fn) };
            if (kind != "field_expression" && kind != "attribute") return {};

            TSNode receiver{ ts_node_child_by_field_name(fn, "argument", 8U) };
            if (ts_node_is_null(receiver))
            {
                receiver = ts_node_child_by_field_name(fn, "object", 6U);
            }
            if (ts_node_is_null(receiver)) return {};

            const std::string_view recvKind{ ts_node_type(receiver) };
            if (recvKind == "identifier" || recvKind == "field_identifier")
            {
                return nodeSlice(receiver, source);
            }
            return {};
        }
    } // namespace

    [[nodiscard]] std::string normalizeRelativePath(
        const std::string_view rawPath,
        const std::string_view rootDir)
    {
        if (rawPath.empty()) return {};

        std::string slashed{ rawPath };
        std::replace(slashed.begin(), slashed.end(), '\\', '/');

        std::filesystem::path p{ std::move(slashed) };
        if (!rootDir.empty() && p.is_absolute())
        {
            std::string rootSlashed{ rootDir };
            std::replace(rootSlashed.begin(), rootSlashed.end(), '\\', '/');

            const std::filesystem::path rel{ p.lexically_relative(std::filesystem::path{ std::move(rootSlashed) }) };
            if (!rel.empty() && !rel.generic_string().starts_with(".."))
            {
                p = rel;
            }
        }

        std::string out{ p.lexically_normal().generic_string() };
        while (out.starts_with("./")) out.erase(0ULL, 2ULL);
        if (out == ".") out.clear();
        return out;
    }

    void RepoAnalysisState::clear() noexcept
    {
        m_result = RepoAnalysisResult{};
        m_rootDirectory.clear();
        m_fileIndexByPath.clear();
        ++m_generation;
        m_valid = false;
        m_dirty = true;
    }

    void RepoAnalysisState::setResult(std::string rootDirectory, RepoAnalysisResult result)
    {
        m_rootDirectory = std::move(rootDirectory);
        m_result = std::move(result);
        m_fileIndexByPath.clear();
        m_fileIndexByPath.reserve(m_result.m_files.size());

        for (size_t i{ 0ULL }; i < m_result.m_files.size(); ++i)
        {
            const std::string key{ normalizeRelativePath(m_result.m_files[i].m_filePath, m_rootDirectory) };
            if (!key.empty())
            {
                m_fileIndexByPath.emplace(key, i);
            }
        }

        ++m_generation;
        m_valid = true;
        m_dirty = false;
    }

    const FileAnalysisResult* RepoAnalysisState::findFile(const std::string_view filePath) const noexcept
    {
        if (!m_valid || filePath.empty()) return nullptr;

        const std::string key{ normalizeRelativePath(filePath, m_rootDirectory) };
        if (const auto it{ m_fileIndexByPath.find(key) }; it != m_fileIndexByPath.end())
        {
            return &m_result.m_files[it->second];
        }

        const std::string fallbackKey{ normalizeRelativePath(filePath, {}) };
        if (fallbackKey != key)
        {
            if (const auto it{ m_fileIndexByPath.find(fallbackKey) }; it != m_fileIndexByPath.end())
            {
                return &m_result.m_files[it->second];
            }
        }
        return nullptr;
    }

    const FunctionMetrics* RepoAnalysisState::findEnclosingFunction(
        const std::string_view filePath,
        const uint32_t line1Based) const noexcept
    {
        const FileAnalysisResult* file{ findFile(filePath) };
        if (!file || line1Based == 0U) return nullptr;

        const FunctionMetrics* best{ nullptr };
        uint32_t bestSpan{ std::numeric_limits<uint32_t>::max() };

        for (const FunctionMetrics& fn : file->m_functions)
        {
            if (line1Based >= fn.m_startLine && line1Based <= fn.m_endLine)
            {
                const uint32_t span{ fn.m_endLine - fn.m_startLine };
                if (!best || span < bestSpan)
                {
                    best = &fn;
                    bestSpan = span;
                }
            }
        }
        return best;
    }

    std::string formatCallDepth(const uint32_t depth)
    {
        return (depth == kInfiniteCallDepth) ? "inf" : std::to_string(depth);
    }

    FileAnalysisResult analyzeSyntaxTree(
        const std::string_view filePath,
        const std::string_view source,
        const TSTree* tree,
        const AnalysisConfig& config)
    {
        FileAnalysisResult result{};
        result.m_filePath = std::string{ filePath };
        if (source.empty()) return result;

        // 1. Count physical lines & blank lines in one linear pass
        std::vector<bool> lineBlank{};
        {
            bool curBlank{ true };
            for (const char c : source)
            {
                if (c == '\n')
                {
                    lineBlank.push_back(curBlank);
                    curBlank = true;
                }
                else if (!std::isspace(static_cast<unsigned char>(c)))
                {
                    curBlank = false;
                }
            }
            if (source.back() != '\n') lineBlank.push_back(curBlank);
        }

        result.m_totalLines = static_cast<uint32_t>(lineBlank.size());
        std::vector<uint8_t> lineFlags(lineBlank.size(), 0U);

        auto markRange = [&](const TSNode node, const uint8_t flag) noexcept
        {
            const uint32_t startRow{ ts_node_start_point(node).row };
            const uint32_t endRow{ ts_node_end_point(node).row };
            const uint32_t cappedEnd{ std::min<uint32_t>(endRow, static_cast<uint32_t>(lineFlags.size() - 1ULL)) };
            for (uint32_t r{ startRow }; r <= cappedEnd; ++r)
            {
                lineFlags[r] |= flag;
            }
        };

        if (!tree) return result;

        // 2. Single-pass iterative TSTreeCursor DFS
        TSTreeCursor cursor{ ts_tree_cursor_new(ts_tree_root_node(tree)) };
        std::vector<size_t> functionStack{};
        std::vector<std::unordered_map<std::string, std::string>> varTypeStack{};
        uint32_t topLevelComplexity{ 0U };

        auto addComplexity = [&](const uint32_t delta) noexcept
        {
            if (!functionStack.empty())
            {
                result.m_functions[functionStack.back()].m_cyclomaticComplexity += delta;
            }
            else
            {
                topLevelComplexity += delta;
            }
        };

        auto recordComplexitySpan = [&](const TSNode tokenNode)
        {
            result.m_complexitySpans.push_back(MetricSpan{
                ts_node_start_byte(tokenNode),
                ts_node_end_byte(tokenNode),
                ts_node_start_point(tokenNode).row + 1U
            });
        };

        auto emitToken = [&](const uint64_t hash, const TSNode node)
        {
            if (functionStack.empty()) return;
            result.m_normalizedTokens.push_back(AstToken{ hash, ts_node_start_point(node).row + 1U });
        };

        auto lookupVarType = [&](const std::string_view varName) -> std::string
        {
            if (varName.empty()) return {};
            const std::string key{ varName };
            for (size_t i{ varTypeStack.size() }; i > 0ULL; --i)
            {
                const auto& map{ varTypeStack[i - 1ULL] };
                if (const auto it{ map.find(key) }; it != map.end())
                {
                    return it->second;
                }
            }
            return {};
        };

        bool descending{ true };
        for (;;)
        {
            const TSNode node{ ts_tree_cursor_current_node(&cursor) };
            const std::string_view kind{ ts_node_type(node) };
            const bool plainElse{ isPlainElseClause(node, kind) };

            if (descending)
            {
                if (isCommentNode(kind))
                {
                    markRange(node, kLineComment);
                    descending = false;
                    continue;
                }

                if (config.m_ignoreImports && isImportNode(kind))
                {
                    markRange(node, kLineCode);
                    descending = false;
                    continue;
                }

                if (isFunctionNode(kind))
                {
                    FunctionMetrics fn{};
                    fn.m_name = extractFunctionName(node, source);
                    fn.m_startLine = ts_node_start_point(node).row + 1U;
                    fn.m_endLine = ts_node_end_point(node).row + 1U;
                    fn.m_paramCount = extractParamCount(node, source);
                    fn.m_cyclomaticComplexity = 0U;
                    functionStack.push_back(result.m_functions.size());
                    varTypeStack.emplace_back();
                    result.m_functions.push_back(std::move(fn));
                }

                if (!varTypeStack.empty() &&
                    (kind == "parameter_declaration" || kind == "declaration" || kind == "for_range_loop"))
                {
                    recordDeclaredVarType(node, source, varTypeStack.back());
                }

                if (isStatementNode(kind))
                {
                    ++result.m_logicalStatements;
                    if (!functionStack.empty())
                    {
                        ++result.m_functions[functionStack.back()].m_logicalStatements;
                    }
                }

                // Cyclomatic complexity: control-flow branches, plain else, and all short-circuit boolean ops
                if (isBranchNode(kind))
                {
                    if (kind == "case_statement" && ts_node_is_null(ts_node_child_by_field_name(node, "value", 5U)))
                    {
                        // default label does not add a case branch
                    }
                    else
                    {
                        addComplexity(1U);
                        recordComplexitySpan(extractBranchTokenNode(node, kind));
                    }
                }
                else if (plainElse)
                {
                    addComplexity(1U);
                    recordComplexitySpan(extractBranchTokenNode(node, kind));
                }
                else if (kind == "binary_expression" || kind == "boolean_operator")
                {
                    const TSNode op{ ts_node_child_by_field_name(node, "operator", 8U) };
                    if (!ts_node_is_null(op))
                    {
                        const std::string_view opText{ nodeSlice(op, source) };
                        if (opText == "&&" || opText == "||" || opText == "and" || opText == "or")
                        {
                            addComplexity(1U);
                            recordComplexitySpan(op);
                        }
                    }
                }

                // Call graph extraction + normalized AST tokens for structural clone detection
                if (isCallNode(kind))
                {
                    emitToken(kTokCallEnter, node);
                    const std::string_view callee{ extractCalleeName(node, source) };
                    if (!callee.empty())
                    {
                        if (config.m_preserveCalleeNames)
                        {
                            emitToken(fnv1a(callee, kTokCallEnter), node);
                        }
                        if (!functionStack.empty())
                        {
                            const TSNode args{ ts_node_child_by_field_name(node, "arguments", 9U) };
                            const uint16_t argCount{ countNamedNonCommentChildren(args) };
                            const bool isExtMember{ isExternalMemberCallNode(node, source) };
                            std::string recvType{};
                            if (isExtMember)
                            {
                                recvType = lookupVarType(extractReceiverIdentifier(node, source));
                            }
                            FunctionMetrics& curFn{ result.m_functions[functionStack.back()] };
                            curFn.m_callees.emplace_back(callee);
                            curFn.m_callSites.push_back(CallSite{
                                std::string{ callee },
                                std::move(recvType),
                                argCount,
                                isExtMember
                            });
                        }
                    }
                }
                else if (isStringNode(kind))
                {
                    markRange(node, kLineCode);
                    emitToken(kTokStr, node);
                    descending = false;
                    continue;
                }
                else if (isNumberNode(kind))
                {
                    markRange(node, kLineCode);
                    emitToken(kTokNum, node);
                    descending = false;
                    continue;
                }
                else if (isBoolOrNullNode(kind))
                {
                    markRange(node, kLineCode);
                    emitToken(kTokBool, node);
                    descending = false;
                    continue;
                }
                else if (isBranchNode(kind) || plainElse ||
                         kind == "return_statement" || kind == "assignment_expression" || kind == "assignment")
                {
                    emitToken(fnv1a(kind), node);
                }

                // Leaf classification (code vs style-only punctuation)
                if (ts_node_child_count(node) == 0U)
                {
                    const std::string_view text{ nodeSlice(node, source) };
                    if (isPureStylePunctuation(text))
                    {
                        markRange(node, kLineStyle);
                    }
                    else
                    {
                        markRange(node, kLineCode);
                        if (isIdentifierNode(kind))
                        {
                            emitToken(kTokId, node);
                        }
                        else if (!ts_node_is_named(node))
                        {
                            emitToken(fnv1a(text), node);
                        }
                    }
                }

                if (ts_tree_cursor_goto_first_child(&cursor)) continue;
                descending = false;
            }
            else
            {
                if (isCallNode(kind)) emitToken(kTokCallExit, node);
                else if (isBranchNode(kind) || plainElse) emitToken(kTokBlockExit, node);

                if (isFunctionNode(kind) && !functionStack.empty())
                {
                    functionStack.pop_back();
                    if (!varTypeStack.empty()) varTypeStack.pop_back();
                }

                if (ts_tree_cursor_goto_next_sibling(&cursor))
                {
                    descending = true;
                    continue;
                }
                if (!ts_tree_cursor_goto_parent(&cursor)) break;
            }
        }

        ts_tree_cursor_delete(&cursor);

        // 3. Finalize line counts, deduplicate callees, & sum complexity
        for (size_t i{ 0ULL }; i < lineBlank.size(); ++i)
        {
            if (lineBlank[i])
            {
                ++result.m_blankLines;
            }
            else
            {
                const uint8_t f{ lineFlags[i] };
                if (f & kLineCode) ++result.m_codeLines;
                else if (f & kLineStyle) ++result.m_styleOnlyLines;
                if (f & kLineComment) ++result.m_commentLines;
            }
        }

        result.m_totalComplexity = topLevelComplexity;
        for (FunctionMetrics& fn : result.m_functions)
        {
            result.m_totalComplexity += fn.m_cyclomaticComplexity;
            std::sort(fn.m_callees.begin(), fn.m_callees.end());
            fn.m_callees.erase(std::unique(fn.m_callees.begin(), fn.m_callees.end()), fn.m_callees.end());
        }

        result.m_totalAstTokens = result.m_normalizedTokens.size();
        return result;
    }

    FileAnalysisResult analyzeSource(
        const std::string_view filePath,
        const std::string_view source,
        const TSLanguage* language,
        const AnalysisConfig& config)
    {
        if (!language) return FileAnalysisResult{ std::string{ filePath } };

        TSParser* parser{ ts_parser_new() };
        if (!parser) return FileAnalysisResult{ std::string{ filePath } };

        ts_parser_set_language(parser, language);
        TSTree* tree{ ts_parser_parse_string(parser, nullptr, source.data(), static_cast<uint32_t>(source.size())) };
        FileAnalysisResult result{ analyzeSyntaxTree(filePath, source, tree, config) };

        if (tree) ts_tree_delete(tree);
        ts_parser_delete(parser);
        return result;
    }

    RepoAnalysisResult aggregateRepoAnalysis(
        std::vector<FileAnalysisResult> fileResults,
        const AnalysisConfig& config)
    {
        RepoAnalysisResult repo{};
        repo.m_files = std::move(fileResults);

        const size_t W{ config.m_cloneWindowTokens };
        const size_t minDistinct{ std::min(W, config.m_minDistinctWindowTokens) };
        const uint64_t highPow{ (W > 0ULL) ? powRollingBase(W - 1ULL) : 1ULL };

        std::unordered_map<uint64_t, std::vector<CloneOccurrence>> hashToOccurrences{};
        std::vector<std::vector<uint8_t>> dupMasks(repo.m_files.size());
        std::unordered_map<uint64_t, size_t> windowTokenCounts{};

        for (size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
        {
            const FileAnalysisResult& f{ repo.m_files[fIdx] };
            repo.m_totalCodeLines += f.m_codeLines;
            repo.m_totalCommentLines += f.m_commentLines;
            repo.m_totalBlankLines += f.m_blankLines;
            repo.m_totalStyleLines += f.m_styleOnlyLines;
            repo.m_totalStatements += f.m_logicalStatements;
            repo.m_totalComplexity += f.m_totalComplexity;
            repo.m_totalAstTokens += f.m_totalAstTokens;

            const auto& tokens = f.m_normalizedTokens;
            dupMasks[fIdx].assign(tokens.size(), 0U);
            if (W == 0ULL || tokens.size() < W) continue;

            windowTokenCounts.clear();
            uint64_t rolling{ 0ULL };

            for (size_t i{ 0ULL }; i < tokens.size(); ++i)
            {
                const uint64_t entering{ tokens[i].m_hash };
                ++windowTokenCounts[entering];

                if (i < W)
                {
                    rolling = rolling * kRollingBase + entering;
                    if (i + 1ULL < W) continue;
                }
                else
                {
                    const uint64_t leaving{ tokens[i - W].m_hash };
                    if (const auto it{ windowTokenCounts.find(leaving) }; it != windowTokenCounts.end())
                    {
                        if (--it->second == 0ULL) windowTokenCounts.erase(it);
                    }
                    rolling = (rolling - leaving * highPow) * kRollingBase + entering;
                }

                if (windowTokenCounts.size() < minDistinct) continue;

                const size_t startIdx{ i + 1ULL - W };
                hashToOccurrences[rolling].push_back(CloneOccurrence{
                    f.m_filePath,
                    tokens[startIdx].m_line,
                    tokens[i].m_line,
                    startIdx,
                    W
                });
            }
        }

        std::unordered_map<std::string_view, size_t> pathToIdx{};
        pathToIdx.reserve(repo.m_files.size());
        for (size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
        {
            pathToIdx.emplace(repo.m_files[fIdx].m_filePath, fIdx);
        }

        for (auto& [hash, occs] : hashToOccurrences)
        {
            if (!hasNonOverlappingPair(occs)) continue;

            for (const CloneOccurrence& occ : occs)
            {
                const size_t fIdx{ pathToIdx.at(occ.m_filePath) };
                for (size_t k{ 0ULL }; k < occ.m_tokenCount; ++k)
                {
                    dupMasks[fIdx][occ.m_tokenStart + k] = 1U;
                }
            }
            repo.m_cloneGroups.push_back(CloneGroup{ hash, std::move(occs) });
        }

        for (size_t fIdx{ 0ULL }; fIdx < dupMasks.size(); ++fIdx)
        {
            size_t fileDupTokens{ 0ULL };
            auto& dupLines = repo.m_files[fIdx].m_duplicatedLines;
            dupLines.clear();
            const auto& tokens = repo.m_files[fIdx].m_normalizedTokens;

            for (size_t tIdx{ 0ULL }; tIdx < dupMasks[fIdx].size(); ++tIdx)
            {
                if (dupMasks[fIdx][tIdx] != 0U)
                {
                    ++fileDupTokens;
                    const uint32_t line{ tokens[tIdx].m_line };
                    if (dupLines.empty() || dupLines.back() != line)
                    {
                        dupLines.push_back(line);
                    }
                }
            }
            std::sort(dupLines.begin(), dupLines.end());
            dupLines.erase(std::unique(dupLines.begin(), dupLines.end()), dupLines.end());

            repo.m_files[fIdx].m_duplicatedAstTokens = fileDupTokens;
            repo.m_duplicatedAstTokens += fileDupTokens;
        }

        computeCallGraphAndViolations(repo, config);
        return repo;
    }
}