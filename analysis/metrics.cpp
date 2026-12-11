#include "analysis/metrics.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <utility>

namespace rogue
{
    static constexpr uint8_t kMetricLineCode{ 1U << 0U };
    static constexpr uint8_t kMetricLineComment{ 1U << 1U };
    static constexpr uint8_t kMetricLineStyle{ 1U << 2U };
    static constexpr uint64_t kCloneRollingBase{ 0x9E3779B185EBCA87ULL };

    static constexpr uint64_t kTokId{ hashAstTokenFnv1a("$ID") };
    static constexpr uint64_t kTokStr{ hashAstTokenFnv1a("$STR") };
    static constexpr uint64_t kTokNum{ hashAstTokenFnv1a("$NUM") };
    static constexpr uint64_t kTokBool{ hashAstTokenFnv1a("$BOOL") };

    static constexpr uint64_t kTokCallEnter{ hashAstTokenFnv1a("$CALL(") };
    static constexpr uint64_t kTokCallExit{ hashAstTokenFnv1a("$CALL)") };
    static constexpr uint64_t kTokBlockExit{ hashAstTokenFnv1a("$END") };

    std::string normalizeAnalysisPath(const std::string_view rawPath, const std::string_view rootDir)
    {
        if(rawPath.empty()) return {};

        std::string slashed{ rawPath };
        std::replace(slashed.begin(), slashed.end(), '\\', '/');
        std::filesystem::path p{ std::move(slashed) };

        if(!rootDir.empty() && p.is_absolute())
        {
            std::string rootSlashed{ rootDir };
            std::replace(rootSlashed.begin(), rootSlashed.end(), '\\', '/');
            const std::filesystem::path rel{ p.lexically_relative(std::filesystem::path{ std::move(rootSlashed) }) };
            if(!rel.empty() && !rel.generic_string().starts_with(".."))
            {
                p = rel;
            }
        }

        std::string out{ p.lexically_normal().generic_string() };
        while(out.starts_with("./")) out.erase(0ULL, 2ULL);
        return (out == ".") ? std::string{} : out;
    }

    std::string formatCallDepth(const uint32_t depth)
    {
        return (depth == kInfiniteCallDepth) ? std::string{ "inf" } : std::to_string(depth);
    }

    uint64_t powRollingCloneBase(const size_t exp) noexcept
    {
        uint64_t result{ 1ULL };
        uint64_t base{ kCloneRollingBase };
        size_t e{ exp };
        while(e > 0ULL)
        {
            if((e & 1ULL) != 0ULL) result *= base;

            base *= base;
            e >>= 1ULL;
        }
        return result;
    }

    bool isMetricCommentKind(const std::string_view kind) noexcept
    {
        return kind == "comment" || kind == "line_comment" || kind == "block_comment";
    }

    bool isMetricImportKind(const std::string_view kind) noexcept
    {
        return kind == "preproc_include" || kind == "import_statement" ||
               kind == "import_from_statement" || kind == "import_declaration" ||
               kind == "import_spec" || kind == "use_declaration" ||
               kind == "using_directive" || kind == "using_declaration" ||
               kind == "package_clause" || kind == "package_declaration";
    }

    bool isMetricFunctionKind(const std::string_view kind) noexcept
    {
        return kind == "function_definition" || kind == "method_definition" ||
               kind == "method_declaration" || kind == "constructor_declaration" ||
               kind == "function_declaration" || kind == "function_item" ||
               kind == "lambda_expression" || kind == "arrow_function" ||
               kind == "closure_expression";
    }

    bool isMetricTypeScopeKind(const std::string_view kind) noexcept
    {
        return kind == "class_specifier" || kind == "struct_specifier" ||
               kind == "class_declaration" || kind == "abstract_class_declaration" ||
               kind == "struct_declaration" || kind == "interface_declaration" ||
               kind == "record_declaration" || kind == "class_definition" ||
               kind == "impl_item" || kind == "trait_item";
    }

    bool isMetricBranchKind(const std::string_view kind) noexcept
    {
        return kind == "if_statement" || kind == "if_expression" ||
               kind == "elif_clause" || kind == "for_statement" ||
               kind == "for_range_loop" || kind == "for_in_statement" ||
               kind == "for_of_statement" || kind == "foreach_statement" ||
               kind == "while_statement" || kind == "do_statement" ||
               kind == "case_statement" || kind == "switch_section" ||
               kind == "catch_clause" || kind == "except_clause" ||
               kind == "conditional_expression" || kind == "ternary_expression" ||
               kind == "match_arm" || kind == "case_clause" ||
               kind == "list_comprehension";
    }

    bool isMetricPlainElse(const TSNode node, const std::string_view kind) noexcept
    {
        if(ts_node_is_null(node) || kind != "else_clause") return false;

        if(ts_node_named_child_count(node) > 0U)
        {
            const std::string_view ck{ ts_node_type(ts_node_named_child(node, 0U)) };
            if(ck == "if_statement" || ck == "if_expression") return false;
        }

        return true;
    }

    bool isMetricStatementKind(const std::string_view kind) noexcept
    {
        return kind == "declaration" || kind == "let_declaration" ||
               kind == "local_variable_declaration" || kind == "lexical_declaration" ||
               kind == "short_var_declaration" || kind == "var_declaration" ||
               kind == "field_declaration" || kind == "expression_statement" ||
               kind == "return_statement" || kind == "break_statement" ||
               kind == "continue_statement" || kind == "throw_statement" ||
               kind == "raise_statement" || kind == "assert_statement" ||
               kind == "assignment" || kind == "augmented_assignment" ||
               kind == "if_statement" || kind == "for_statement" ||
               kind == "for_range_loop" || kind == "while_statement";
    }

    bool isMetricCallKind(const std::string_view kind) noexcept
    {
        return kind == "call_expression" || kind == "call" ||
               kind == "method_invocation" || kind == "invocation_expression";
    }

    bool isMetricMemberAccessKind(const std::string_view kind) noexcept
    {
        return kind == "field_expression" || kind == "member_expression" ||
               kind == "member_access_expression" || kind == "selector_expression" ||
               kind == "field_access" || kind == "attribute";
    }

    bool isMetricSelfReceiverNode(const TSNode receiver, const std::string_view source) noexcept
    {
        if(ts_node_is_null(receiver)) return false;

        const std::string_view kind{ ts_node_type(receiver) };
        if(kind == "this" || kind == "self" || kind == "super" || kind == "base")
        {
            return true;
        }

        const std::string_view text{ trimAsciiView(astNodeText(receiver, source)) };
        return text == "this" || text == "*this" || text == "self" || text == "cls";
    }

    bool isMetricStringKind(const std::string_view kind) noexcept
    {
        return kind == "string_literal" || kind == "raw_string_literal" ||
               kind == "interpreted_string_literal" || kind == "verbatim_string_literal" ||
               kind == "char_literal" || kind == "character_literal" ||
               kind == "rune_literal" || kind == "string" ||
               kind == "concatenated_string" || kind == "template_string";
    }

    bool isMetricNumberKind(const std::string_view kind) noexcept
    {
        return kind == "number_literal" || kind == "integer_literal" ||
               kind == "int_literal" || kind == "float_literal" ||
               kind == "real_literal" || kind == "decimal_integer_literal" ||
               kind == "hex_integer_literal" || kind == "decimal_floating_point_literal" ||
               kind == "integer" || kind == "float" || kind == "number";
    }

    bool isMetricBoolOrNullKind(const std::string_view kind) noexcept
    {
        return kind == "true" || kind == "false" || kind == "boolean_literal" ||
               kind == "null" || kind == "null_literal" || kind == "nullptr" ||
               kind == "nil" || kind == "none";
    }

    bool isPureStylePunctuation(const std::string_view text) noexcept
    {
        if(text.empty()) return true;

        for (const char c : text)
        {
            if(c != '{'
                && c != '}'
                && c != '('
                && c != ')'
                && c != '['
                && c != ']'
                && c != ';'
                && c != ','
                && c != ':')
            {
                return false;
            }
        }
        return true;
    }

    std::string_view unqualifiedSymbolTail(const std::string_view name) noexcept
    {
        const size_t col{ name.rfind("::") };
        if(col != std::string_view::npos && (col + 2ULL) < name.size())
        {
            return name.substr(col + 2ULL);
        }

        const size_t dot{ name.rfind('.') };
        if(dot != std::string_view::npos && (dot + 1ULL) < name.size())
        {
            return name.substr(dot + 1ULL);
        }

        return name;
    }

    std::string_view symbolScopeHead(const std::string_view name) noexcept
    {
        const size_t col{ name.rfind("::") };
        if(col != std::string_view::npos) return name.substr(0ULL, col);

        const size_t dot{ name.rfind('.') };
        if(dot != std::string_view::npos) return name.substr(0ULL, dot);

        return {};
    }

    // Walks any grammar's AST type subtree to locate a concrete non-generic user type identifier.
    // Skips generic/template wrappers (`std::vector<T>`) and built-in primitive AST nodes automatically.
    std::string extractLeafTypeIdentifierFromAst(const TSNode typeSubtree, const std::string_view source)
    {
        if(ts_node_is_null(typeSubtree)) return {};

        const std::string_view kind{ ts_node_type(typeSubtree) };

        if(kind == "template_type"
            || kind == "generic_type"
            || kind == "array_type"
            || kind == "slice_type"
            || kind == "map_type"
            || kind == "primitive_type"
            || kind == "predefined_type"
            || kind == "builtin_type"
            || kind == "sized_type_specifier"
            || kind == "integral_type"
            || kind == "floating_point_type"
            || kind == "boolean_type"
            || kind == "void_type"
            || kind == "implicit_type"
            || kind == "auto")
        {
            return {};
        }

        if(kind == "type_identifier")
        {
            return std::string{ trimAsciiView(astNodeText(typeSubtree, source)) };
        }

        if(kind == "qualified_identifier"
            || kind == "scoped_type_identifier"
            || kind == "qualified_name"
            || kind == "nested_type_identifier")
        {
            const TSNode nm{ ts_node_child_by_field_name(typeSubtree, "name", 4U) };
            if(!ts_node_is_null(nm)) return extractLeafTypeIdentifierFromAst(nm, source);

            return std::string{ unqualifiedSymbolTail(trimAsciiView(astNodeText(typeSubtree, source))) };
        }

        const uint32_t cc{ ts_node_named_child_count(typeSubtree) };
        for(uint32_t i{ 0U }; i < cc; ++i)
        {
            std::string found{ extractLeafTypeIdentifierFromAst(ts_node_named_child(typeSubtree, i), source) };
            if(!found.empty()) return found;
        }

        if(kind == "identifier")
        {
            return std::string{ trimAsciiView(astNodeText(typeSubtree, source)) };
        }

        return {};
    }

    std::string_view extractBindingIdentifierFromAst(TSNode bindingNode, const std::string_view source) noexcept
    {
        for(int depth{ 0 }; depth < 6 && !ts_node_is_null(bindingNode); ++depth)
        {
            const std::string_view kind{ ts_node_type(bindingNode) };
            if(kind == "function_declarator") return {};

            if(kind == "identifier" || kind == "field_identifier" || kind == "property_identifier")
            {
                return trimAsciiView(astNodeText(bindingNode, source));
            }

            TSNode inner{ ts_node_child_by_field_name(bindingNode, "name", 4U) };
            if(ts_node_is_null(inner)) inner = ts_node_child_by_field_name(bindingNode, "declarator", 10U);

            if(ts_node_is_null(inner)) inner = ts_node_child_by_field_name(bindingNode, "pattern", 7U);

            if(ts_node_is_null(inner) && ts_node_named_child_count(bindingNode) > 0U)
            {
                inner = ts_node_named_child(bindingNode, 0U);
            }

            bindingNode = inner;
        }
        return {};
    }

    void recordAstVariableBinding(
        const TSNode node,
        const std::string_view source,
        std::unordered_map<std::string, std::string>& scopeBindings)
    {
        TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
        if(ts_node_is_null(typeNode)) return;

        const std::string typeName{ extractLeafTypeIdentifierFromAst(typeNode, source) };
        if(typeName.empty()) return;

        TSNode target{ ts_node_child_by_field_name(node, "name", 4U) };
        if(ts_node_is_null(target)) target = ts_node_child_by_field_name(node, "pattern", 7U);

        if(ts_node_is_null(target)) target = ts_node_child_by_field_name(node, "declarator", 10U);

        if(ts_node_is_null(target)) target = ts_node_child_by_field_name(node, "left", 4U);

        if(!ts_node_is_null(target))
        {
            const std::string_view varName{ extractBindingIdentifierFromAst(target, source) };
            if(!varName.empty())
            {
                scopeBindings[std::string{ varName }] = typeName;
                return;
            }
        }

        // Multi-declarator statements (Java/C#/C/C++/TS `Type a = ..., b = ...;`)
        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i)
        {
            const TSNode ch{ ts_node_named_child(node, i) };
            if(ch.id == typeNode.id) continue;

            const std::string_view ck{ ts_node_type(ch) };
            if(ck == "variable_declarator" || ck == "init_declarator")
            {
                const std::string_view varName{ extractBindingIdentifierFromAst(ch, source) };
                if(!varName.empty()) scopeBindings[std::string{ varName }] = typeName;
            }
        }
    }

    std::string extractAstFunctionIdentity(
        const TSNode fnNode,
        const std::string_view source,
        const std::string_view enclosingTypeScope,
        std::string& outOwnerScope)
    {
        outOwnerScope.assign(enclosingTypeScope.data(), enclosingTypeScope.size());

        // Go method receiver: `func (r *Receiver) Name()`
        if(const TSNode recv{ ts_node_child_by_field_name(fnNode, "receiver", 8U) }; !ts_node_is_null(recv))
        {
            const std::string recvType{ extractLeafTypeIdentifierFromAst(recv, source) };
            if(!recvType.empty()) outOwnerScope = recvType;
        }

        std::string rawName{};
        if(const TSNode nameNode{ ts_node_child_by_field_name(fnNode, "name", 4U) }; !ts_node_is_null(nameNode))
        {
            rawName = std::string{ trimAsciiView(astNodeText(nameNode, source)) };
        }
        else
        {
            TSNode decl{ ts_node_child_by_field_name(fnNode, "declarator", 10U) };
            for(int depth{ 0 }; depth < 5 && !ts_node_is_null(decl); ++depth)
            {
                const std::string_view dk{ ts_node_type(decl) };
                if(dk == "identifier" || dk == "field_identifier" || dk == "qualified_identifier")
                {
                    rawName = std::string{ trimAsciiView(astNodeText(decl, source)) };
                    break;
                }

                decl = ts_node_child_by_field_name(decl, "declarator", 10U);
            }
        }

        if(rawName.empty()) return "<anonymous>";

        const std::string_view explicitScope{ symbolScopeHead(rawName) };
        if(!explicitScope.empty())
        {
            outOwnerScope = std::string{ unqualifiedSymbolTail(explicitScope) };
            return outOwnerScope + "::" + std::string{ unqualifiedSymbolTail(rawName) };
        }

        if(!outOwnerScope.empty())
        {
            return outOwnerScope + "::" + rawName;
        }

        return rawName;
    }

    uint16_t countAstNonCommentChildren(const TSNode listNode) noexcept
    {
        if(ts_node_is_null(listNode)) return 0U;

        uint16_t count{ 0U };
        const uint32_t n{ ts_node_named_child_count(listNode) };
        for(uint32_t i{ 0U }; i < n; ++i)
        {
            if(!isMetricCommentKind(ts_node_type(ts_node_named_child(listNode, i))))
            {
                ++count;
            }
        }
        return count;
    }

    uint16_t extractAstParamCount(const TSNode fnNode, const std::string_view source) noexcept
    {
    	if(ts_node_is_null(fnNode)) return 0U;
    	
        TSNode params{ ts_node_child_by_field_name(fnNode, "parameters", 10U) };
        if(ts_node_is_null(params))
        {
            TSNode decl{ ts_node_child_by_field_name(fnNode, "declarator", 10U) };
            for(int depth{ 0 }; depth < 4 && !ts_node_is_null(decl); ++depth)
            {
                params = ts_node_child_by_field_name(decl, "parameters", 10U);
                if(!ts_node_is_null(params)) break;

                decl = ts_node_child_by_field_name(decl, "declarator", 10U);
            }
        }

        if(ts_node_is_null(params)) return 0U;

        uint16_t count{ countAstNonCommentChildren(params) };
        if(count > 0U)
        {
            const uint32_t n{ ts_node_named_child_count(params) };
            for(uint32_t i{ 0U }; i < n; ++i)
            {
                const TSNode first{ ts_node_named_child(params, i) };
                const std::string_view fk{ ts_node_type(first) };
                if(isMetricCommentKind(fk)) continue;

                if(fk == "self_parameter" || isMetricSelfReceiverNode(first, source))
                {
                    --count;
                }

                break;
            }
        }

        return count;
    }

    TSNode extractAstBranchTokenNode(const TSNode node, const std::string_view kind) noexcept
    {
        const uint32_t childCount{ ts_node_child_count(node) };
        if(kind == "conditional_expression" || kind == "ternary_expression")
        {
            for(uint32_t i{ 0U }; i < childCount; ++i)
            {
                const TSNode child{ ts_node_child(node, i) };
                if(std::string_view{ ts_node_type(child) } == "?") return child;
            }
        }

        for(uint32_t i{ 0U }; i < childCount; ++i)
        {
            const TSNode child{ ts_node_child(node, i) };
            if(ts_node_child_count(child) == 0U) return child;
        }
        return node;
    }

    CallSite extractAstCallSite(
        const TSNode callNode,
        const std::string_view source,
        const std::vector<std::unordered_map<std::string, std::string>>& varTypeStack)
    {
        CallSite site{};
        TSNode args{ ts_node_child_by_field_name(callNode, "arguments", 9U) };
        site.m_argCount = countAstNonCommentChildren(args);

        TSNode fn{ ts_node_child_by_field_name(callNode, "function", 8U) };
        if(ts_node_is_null(fn))
        {
            // Java `method_invocation`: object + name directly on callNode
            const TSNode nameNode{ ts_node_child_by_field_name(callNode, "name", 4U) };
            if(ts_node_is_null(nameNode)) return site;

            site.m_callee = std::string{ trimAsciiView(astNodeText(nameNode, source)) };

            const TSNode objNode{ ts_node_child_by_field_name(callNode, "object", 6U) };
            if(!ts_node_is_null(objNode) && !isMetricSelfReceiverNode(objNode, source))
            {
                site.m_isExternalMemberCall = true;
                const std::string recvIdent{ trimAsciiView(astNodeText(objNode, source)) };
                for(size_t s{ varTypeStack.size() }; s > 0ULL; --s)
                {
                    const auto it{ varTypeStack[s - 1ULL].find(recvIdent) };
                    if(it != varTypeStack[s - 1ULL].end())
                    { site.m_receiverType = it->second; break; }
                }
            }

            return site;
        }

        const std::string_view fnKind{ ts_node_type(fn) };
        if(isMetricMemberAccessKind(fnKind))
        {
            TSNode member{ ts_node_child_by_field_name(fn, "field", 5U) };
            if(ts_node_is_null(member)) member = ts_node_child_by_field_name(fn, "property", 8U);

            if(ts_node_is_null(member)) member = ts_node_child_by_field_name(fn, "attribute", 9U);

            if(ts_node_is_null(member)) member = ts_node_child_by_field_name(fn, "name", 4U);

            if(!ts_node_is_null(member))
            {
                site.m_callee = std::string{ trimAsciiView(astNodeText(member, source)) };
            }

            TSNode receiver{ ts_node_child_by_field_name(fn, "argument", 8U) };
            if(ts_node_is_null(receiver)) receiver = ts_node_child_by_field_name(fn, "object", 6U);

            if(ts_node_is_null(receiver)) receiver = ts_node_child_by_field_name(fn, "operand", 7U);

            if(ts_node_is_null(receiver) && ts_node_named_child_count(fn) >= 2U)
            {
                receiver = ts_node_named_child(fn, 0U);
            }

            if(!isMetricSelfReceiverNode(receiver, source))
            {
                site.m_isExternalMemberCall = true;
                if(!ts_node_is_null(receiver) && isAstIdentifierKind(ts_node_type(receiver)))
                {
                    const std::string recvIdent{ trimAsciiView(astNodeText(receiver, source)) };
                    for(size_t s{ varTypeStack.size() }; s > 0ULL; --s)
                    {
                        const auto it{ varTypeStack[s - 1ULL].find(recvIdent) };
                        if(it != varTypeStack[s - 1ULL].end())
                        { site.m_receiverType = it->second; break; }
                    }
                }
            }

            return site;
        }

        site.m_callee = std::string{ trimAsciiView(astNodeText(fn, source)) };
        return site;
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

        for(size_t i{ 0ULL }; i < m_result.m_files.size(); ++i)
        {
            const std::string key{ normalizeAnalysisPath(m_result.m_files[i].m_filePath, m_rootDirectory) };
            if(!key.empty()) m_fileIndexByPath.emplace(key, i);
        }
        ++m_generation;

        m_valid = true;
        m_dirty = false;
    }

    const FileAnalysisResult* RepoAnalysisState::findFile(const std::string_view filePath) const noexcept
    {
        if(!m_valid || filePath.empty()) return nullptr;

        const std::string key{ normalizeAnalysisPath(filePath, m_rootDirectory) };
        if(const auto it{ m_fileIndexByPath.find(key) }; it != m_fileIndexByPath.end())
        {
            return &m_result.m_files[it->second];
        }

        const std::string fallback{ normalizeAnalysisPath(filePath, {}) };
        if(fallback != key)
        {
            if(const auto it{ m_fileIndexByPath.find(fallback) }; it != m_fileIndexByPath.end())
            {
                return &m_result.m_files[it->second];
            }
        }

        return nullptr;
    }

    const FunctionMetrics* RepoAnalysisState::findEnclosingFunction(const std::string_view filePath, const uint32_t line1Based) const noexcept
    {
        const FileAnalysisResult* file{ findFile(filePath) };
        if(!file || line1Based == 0U) return nullptr;

        const FunctionMetrics* best{ nullptr };
        uint32_t bestSpan{ std::numeric_limits<uint32_t>::max() };
        for (const FunctionMetrics& fn : file->m_functions)
        {
            if(line1Based >= fn.m_startLine && line1Based <= fn.m_endLine)
            {
                const uint32_t span{ fn.m_endLine - fn.m_startLine };
                if(!best || span < bestSpan)
                {
                    best = &fn;
                    bestSpan = span;
                }
            }
        }
        return best;
    }

    WindowMetricsSnapshot RepoAnalysisState::snapshotForCursor(const std::string_view filePath, const uint32_t line1Based) const
    {
        WindowMetricsSnapshot snap{};
        const FileAnalysisResult* file{ findFile(filePath) };
        if(!file) return snap;

        snap.m_duplicatePercent = static_cast<float>(file->duplicationRatio() * 100.0);
        snap.m_fileComplexity = file->m_totalComplexity;

        const FunctionMetrics* best{ nullptr };
        uint32_t bestSpan{ std::numeric_limits<uint32_t>::max() };
        for (const FunctionMetrics& fn : file->m_functions)
        {
            if(line1Based >= fn.m_startLine && line1Based <= fn.m_endLine)
            {
                const uint32_t span{ fn.m_endLine - fn.m_startLine };
                if(!best || span < bestSpan)
                {
                    best = &fn;
                    bestSpan = span;
                }
            }
        }
        if(best)
        {
            snap.m_inFunction = true;
            snap.m_functionName = best->m_name;
            snap.m_functionComplexity = best->m_cyclomaticComplexity;
            snap.m_functionCallDepth = best->m_maxCallDepth;

            snap.m_functionCallDepthInfinite = best->hasInfiniteCallDepth();
        }

        return snap;
    }

    FileAnalysisResult analyzeSyntaxTree(
        const std::string_view filePath,
        const std::string_view source,
        const TSTree* tree,
        const AnalysisConfig& config)
    {
        FileAnalysisResult result{};
        result.m_filePath.assign(filePath.data(), filePath.size());
        if(source.empty()) return result;

        std::vector<bool> lineBlank{};
        bool curBlank{ true };
        for (const char c : source)
        {
            if(c == '\n')
            {
                lineBlank.push_back(curBlank);
                curBlank = true;
            }
            else if(!isAsciiSpaceByte(c))
            {
                curBlank = false;
            }
        }
        if(source.back() != '\n') lineBlank.push_back(curBlank);

        result.m_totalLines = static_cast<uint32_t>(lineBlank.size());
        if(!tree) return result;

        std::vector<uint8_t> lineFlags(lineBlank.size(), 0U);
        const uint32_t maxFlagRow{ static_cast<uint32_t>(lineFlags.size() - 1ULL) };

        TSTreeCursor cursor{ ts_tree_cursor_new(ts_tree_root_node(tree)) };
        std::vector<size_t> functionStack{};
        std::vector<std::string> typeScopeStack{};
        std::vector<std::unordered_map<std::string, std::string>> varTypeStack{};

        uint32_t topLevelComplexity{ 0U };

        bool descending{ true };
        for(;;)
        {
            const TSNode node{ ts_tree_cursor_current_node(&cursor) };
            const std::string_view kind{ ts_node_type(node) };
            const bool plainElse{ isMetricPlainElse(node, kind) };
            const uint32_t startRow{ ts_node_start_point(node).row };

            const uint32_t cappedEndRow{ std::min(ts_node_end_point(node).row, maxFlagRow) };

            if(descending)
            {
                if(isMetricCommentKind(kind))
                {
                    for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineComment;
                    descending = false;
                    continue;
                }

                if(config.m_ignoreImports && isMetricImportKind(kind))
                {
                    for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineCode;
                    descending = false;
                    continue;
                }

                if(isMetricTypeScopeKind(kind))
                {
                    TSNode nm{ ts_node_child_by_field_name(node, "name", 4U) };
                    if(ts_node_is_null(nm)) nm = ts_node_child_by_field_name(node, "type", 4U);

                    typeScopeStack.push_back(extractLeafTypeIdentifierFromAst(nm, source));
                }

                if(isMetricFunctionKind(kind))
                {
                    const std::string_view enclosingScope{
                        typeScopeStack.empty() ? std::string_view{} : std::string_view{ typeScopeStack.back() }
                    };
                    FunctionMetrics fn{};

                    fn.m_name = extractAstFunctionIdentity(node, source, enclosingScope, fn.m_ownerScope);
                    fn.m_startLine = startRow + 1U;
                    fn.m_endLine = ts_node_end_point(node).row + 1U;
                    fn.m_paramCount = extractAstParamCount(node, source);

                    functionStack.push_back(result.m_functions.size());
                    varTypeStack.emplace_back();
                    result.m_functions.push_back(std::move(fn));
                }

                if(!varTypeStack.empty())
                {
                    recordAstVariableBinding(node, source, varTypeStack.back());
                }

                if(isMetricStatementKind(kind))
                {
                    ++result.m_logicalStatements;
                    if(!functionStack.empty())
                    {
                        ++result.m_functions[functionStack.back()].m_logicalStatements;
                    }
                }

                bool addBranchComplexity{ false };
                TSNode branchTokenNode{ node };

                if(isMetricBranchKind(kind))
                {
                    const bool isDefaultCase{
                        kind == "case_statement" && ts_node_is_null(ts_node_child_by_field_name(node, "value", 5U))
                    };
                    if(!isDefaultCase)
                    {
                        addBranchComplexity = true;
                        branchTokenNode = extractAstBranchTokenNode(node, kind);
                    }
                }
                else if(plainElse)
                {
                    addBranchComplexity = true;
                    branchTokenNode = extractAstBranchTokenNode(node, kind);
                }
                else if(kind == "binary_expression" || kind == "boolean_operator")
                {
                    const TSNode op{ ts_node_child_by_field_name(node, "operator", 8U) };
                    if(!ts_node_is_null(op))
                    {
                        const std::string_view opText{ astNodeText(op, source) };
                        if(opText == "&&" || opText == "||" || opText == "and" || opText == "or")
                        {
                            addBranchComplexity = true;
                            branchTokenNode = op;
                        }
                    }
                }

                if(addBranchComplexity)
                {
                    if(!functionStack.empty()) ++result.m_functions[functionStack.back()].m_cyclomaticComplexity;
                    else ++topLevelComplexity;

                    result.m_complexitySpans.push_back(MetricSpan{ ts_node_start_byte(branchTokenNode), ts_node_end_byte(branchTokenNode), ts_node_start_point(branchTokenNode).row + 1U });
                }

                if(isMetricCallKind(kind))
                {
                    if(!functionStack.empty())
                    {
                        result.m_normalizedTokens.push_back(AstToken{ kTokCallEnter, startRow + 1U });
                    }

                    CallSite site{ extractAstCallSite(node, source, varTypeStack) };
                    if(!site.m_callee.empty() && !functionStack.empty())
                    {
                        if(config.m_preserveCalleeNames)
                        {
                            result.m_normalizedTokens.push_back(AstToken{ hashAstTokenFnv1a(site.m_callee, kTokCallEnter), startRow + 1U });
                        }

                        FunctionMetrics& curFn{ result.m_functions[functionStack.back()] };
                        curFn.m_callees.push_back(site.m_callee);
                        curFn.m_callSites.push_back(std::move(site));
                    }
                }
                else if(isMetricStringKind(kind))
                {
                    for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineCode;
                    if(!functionStack.empty()) result.m_normalizedTokens.push_back(AstToken{ kTokStr, startRow + 1U });

                    descending = false;
                    continue;
                }
                else if(isMetricNumberKind(kind))
                {
                    for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineCode;
                    if(!functionStack.empty()) result.m_normalizedTokens.push_back(AstToken{ kTokNum, startRow + 1U });

                    descending = false;
                    continue;
                }
                else if(isMetricBoolOrNullKind(kind))
                {
                    for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineCode;
                    if(!functionStack.empty()) result.m_normalizedTokens.push_back(AstToken{ kTokBool, startRow + 1U });

                    descending = false;
                    continue;
                }
                else if(!functionStack.empty() && (isMetricBranchKind(kind) || plainElse || kind == "return_statement" || kind == "assignment_expression" || kind == "assignment"))
                {
                    result.m_normalizedTokens.push_back(AstToken{ hashAstTokenFnv1a(kind), startRow + 1U });
                }

                if(ts_node_child_count(node) == 0U)
                {
                    const std::string_view text{ astNodeText(node, source) };
                    if(isPureStylePunctuation(text))
                    {
                        for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineStyle;
                    }
                    else
                    {
                        for(uint32_t r{ startRow }; r <= cappedEndRow; ++r) lineFlags[r] |= kMetricLineCode;
                        if(!functionStack.empty())
                        {
                            if(isAstIdentifierKind(kind))
                            {
                                result.m_normalizedTokens.push_back(AstToken{ kTokId, startRow + 1U });
                            }
                            else if(!ts_node_is_named(node))
                            {
                                result.m_normalizedTokens.push_back(AstToken{ hashAstTokenFnv1a(text), startRow + 1U });
                            }
                        }
                    }
                }

                if(ts_tree_cursor_goto_first_child(&cursor)) continue;

                descending = false;
            }
            else
            {
                if(!functionStack.empty())
                {
                    if(isMetricCallKind(kind))
                    {
                        result.m_normalizedTokens.push_back(AstToken{ kTokCallExit, startRow + 1U });
                    }
                    else if(isMetricBranchKind(kind) || plainElse)
                    {
                        result.m_normalizedTokens.push_back(AstToken{ kTokBlockExit, startRow + 1U });
                    }
                }

                if(isMetricFunctionKind(kind) && !functionStack.empty())
                {
                    functionStack.pop_back();
                    if(!varTypeStack.empty()) varTypeStack.pop_back();
                }

                if(isMetricTypeScopeKind(kind) && !typeScopeStack.empty())
                {
                    typeScopeStack.pop_back();
                }

                if(ts_tree_cursor_goto_next_sibling(&cursor))
                {
                    descending = true;
                    continue;
                }

                if(!ts_tree_cursor_goto_parent(&cursor)) break;
            }
        }
        ts_tree_cursor_delete(&cursor);

        for(size_t i{ 0ULL }; i < lineBlank.size(); ++i)
        {
            if(lineBlank[i]) ++result.m_blankLines;
            else
            {
                const uint8_t f{ lineFlags[i] };
                if((f & kMetricLineCode) != 0U) ++result.m_codeLines;
                else if((f & kMetricLineStyle) != 0U) ++result.m_styleOnlyLines;

                if((f & kMetricLineComment) != 0U) ++result.m_commentLines;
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

    FileAnalysisResult analyzeSourceWithParser(
        TSParser* parser,
        const Language lang,
        const std::string_view filePath,
        const std::string_view source,
        const AnalysisConfig& config)
    {
        const TSTreePtr tree{ parseSourceOnce(parser, lang, source) };
        return analyzeSyntaxTree(filePath, source, tree.get(), config);
    }

    bool hasNonOverlappingClonePair(const std::vector<CloneOccurrence>& occs) noexcept
    {
        if(occs.size() < 2ULL) return false;

        const std::string_view firstFile{ occs.front().m_filePath };
        for(size_t i{ 1ULL }; i < occs.size(); ++i)
        {
            if(occs[i].m_filePath != firstFile) return true;
        }

        return occs.back().m_tokenStart >= (occs.front().m_tokenStart + occs.front().m_tokenCount);
    }

    std::unordered_set<size_t> collectReachableCallees(const size_t startNode, const std::vector<std::vector<size_t>>& adj)
    {
        std::unordered_set<size_t> visited{};
        std::vector<size_t> stack{ startNode };
        while(!stack.empty())
        {
            const size_t cur{ stack.back() };
            stack.pop_back();
            if(!visited.insert(cur).second) continue;

            for (const size_t next : adj[cur])
            {
                if(!visited.contains(next)) stack.push_back(next);
            }
        }
        return visited;
    }

    std::string formatViolationDiamondDiagram(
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
        const size_t innerWidth{ maxBranchLen + 6ULL };
        const std::string indent(rootLbl.size() + 3ULL, ' ');

        std::string topDashes{};
        const size_t topDashCount{ innerWidth - 4ULL - topLbl.size() };
        for(size_t i{ 0ULL }; i < topDashCount; ++i) topDashes += "─";

        const std::string topLine{ indent + "╭── " + topLbl + " " + topDashes + "╮\n" };
        const std::string midLine{ rootLbl + " ──┤" + std::string(innerWidth, ' ') + "├──▶ " + sinkLbl + "\n" };

        std::string botLine{};
        if(botLbl.empty())
        {
            std::string fullDashes{};
            for(size_t i{ 0ULL }; i < innerWidth; ++i) fullDashes += "─";
            botLine = indent + "╰" + fullDashes + "╯";
        }
        else
        {
            std::string botDashes{};
            const size_t botDashCount{ innerWidth - 4ULL - botLbl.size() };
            for(size_t i{ 0ULL }; i < botDashCount; ++i) botDashes += "─";
            botLine = indent + "╰── " + botLbl + " " + botDashes + "╯";
        }

        return topLine + midLine + botLine;
    }

    bool linkMatchingCallTargets(
        const size_t callerId,
        const std::vector<size_t>& candidates,
        const std::vector<const FunctionMetrics*>& fnPtrs,
        const uint16_t argCount,
        const bool isExternalMember,
        std::vector<std::vector<size_t>>& adj,
        std::vector<std::unordered_map<size_t, size_t>>& callCounts,
        std::vector<size_t>& inDegree)
    {
        std::vector<size_t> matched{};
        matched.reserve(candidates.size());
        for (const size_t targetId : candidates)
        {
            if(isExternalMember && targetId == callerId) continue;

            if(fnPtrs[targetId]->m_paramCount == argCount)
            {
                matched.push_back(targetId);
            }
        }

        if(matched.empty() && !isExternalMember && candidates.size() == 1ULL)
        {
            matched.push_back(candidates[0]);
        }

        if(matched.empty()) return false;

        for (const size_t targetId : matched)
        {
            if(targetId != callerId && ++callCounts[callerId][targetId] == 1ULL)
            {
                adj[callerId].push_back(targetId);
                ++inDegree[targetId];
            }
        }
        return true;
    }

    void computeRepoCallGraphAndViolations(RepoAnalysisResult& repo, const AnalysisConfig& config)
    {
        struct FnNodeRef
        {
            size_t m_fileIdx;
            size_t m_fnIdx;
        };

        std::vector<FnNodeRef> nodes{};
        std::vector<const FunctionMetrics*> fnPtrs{};
        for(size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
        {
            for(size_t fnIdx{ 0ULL }; fnIdx < repo.m_files[fIdx].m_functions.size(); ++fnIdx)
            {
                nodes.push_back(FnNodeRef{ fIdx, fnIdx });
                fnPtrs.push_back(&repo.m_files[fIdx].m_functions[fnIdx]);
            }
        }

        const size_t n{ nodes.size() };
        if(n == 0ULL) return;

        std::unordered_map<std::string, std::vector<size_t>> byScopedKey{};
        std::unordered_map<std::string_view, std::vector<size_t>> byShortName{};
        byScopedKey.reserve(n);
        byShortName.reserve(n);

        for(size_t id{ 0ULL }; id < n; ++id)
        {
            const FunctionMetrics& fn{ *fnPtrs[id] };
            if(fn.m_name.empty() || fn.m_name == "<anonymous>") continue;

            const std::string_view shortName{ unqualifiedSymbolTail(fn.m_name) };
            byShortName[shortName].push_back(id);
            byScopedKey[fn.m_name].push_back(id);
            if(!fn.m_ownerScope.empty())
            {
                byScopedKey[fn.m_ownerScope + "::" + std::string{ shortName }].push_back(id);
            }
        }

        std::vector<std::vector<size_t>> adj(n);
        std::vector<std::unordered_map<size_t, size_t>> callCounts(n);
        std::vector<size_t> inDegree(n, 0ULL);

        for(size_t callerId{ 0ULL }; callerId < n; ++callerId)
        {
            const size_t callerFileIdx{ nodes[callerId].m_fileIdx };
            const FunctionMetrics& callerFn{ *fnPtrs[callerId] };

            for (const CallSite& site : callerFn.m_callSites)
            {
                if(site.m_callee.empty()) continue;

                const std::string_view shortCallee{ unqualifiedSymbolTail(site.m_callee) };

                if(site.m_isExternalMemberCall)
                {
                    if(site.m_receiverType.empty()) continue;

                    const std::string key{ site.m_receiverType + "::" + std::string{ shortCallee } };
                    if(const auto it{ byScopedKey.find(key) }; it != byScopedKey.end())
                    {
                        (void)linkMatchingCallTargets(
                            callerId,
                            it->second,
                            fnPtrs,
                            site.m_argCount,
                            true,
                            adj,
                            callCounts,
                            inDegree);
                    }

                    continue;
                }

                const std::string_view explicitHead{ symbolScopeHead(site.m_callee) };
                const std::string normExplicit{
                    explicitHead.empty()
                        ? site.m_callee
                        : (std::string{ unqualifiedSymbolTail(explicitHead) } + "::" + std::string{ shortCallee })
                };

                bool resolved{ false };
                if(const auto it{ byScopedKey.find(normExplicit) }; it != byScopedKey.end())
                {
                    resolved = linkMatchingCallTargets(
                        callerId,
                        it->second,
                        fnPtrs,
                        site.m_argCount,
                        false,
                        adj,
                        callCounts,
                        inDegree);
                }

                if(!resolved && !callerFn.m_ownerScope.empty() && explicitHead.empty())
                {
                    const std::string siblingKey{ callerFn.m_ownerScope + "::" + std::string{ shortCallee } };
                    if(const auto it{ byScopedKey.find(siblingKey) }; it != byScopedKey.end())
                    {
                        resolved = linkMatchingCallTargets(
                            callerId,
                            it->second,
                            fnPtrs,
                            site.m_argCount,
                            false,
                            adj,
                            callCounts,
                            inDegree);
                    }
                }

                if(!resolved)
                {
                    if(const auto it{ byShortName.find(shortCallee) }; it != byShortName.end())
                    {
                        std::vector<size_t> sameFile{};
                        for (const size_t tid : it->second)
                        {
                            if(nodes[tid].m_fileIdx == callerFileIdx) sameFile.push_back(tid);
                        }

                        if(!sameFile.empty())
                        {
                            resolved = linkMatchingCallTargets(
                                callerId,
                                sameFile,
                                fnPtrs,
                                site.m_argCount,
                                false,
                                adj,
                                callCounts,
                                inDegree);
                        }

                        if(!resolved)
                        {
                            (void)linkMatchingCallTargets(
                                callerId,
                                it->second,
                                fnPtrs,
                                site.m_argCount,
                                false,
                                adj,
                                callCounts,
                                inDegree);
                        }
                    }
                }
            }
        }

        // Iterative Tarjan SCC + topological call-depth propagation
        constexpr size_t kUnvisited{ std::numeric_limits<size_t>::max() };
        std::vector<size_t> disc(n, kUnvisited);
        std::vector<size_t> low(n, 0ULL);
        std::vector<bool> onStack(n, false);

        std::vector<size_t> tarjanStack{};
        std::vector<size_t> nodeToScc(n, kUnvisited);
        std::vector<std::vector<size_t>> sccs{};
        size_t nextDisc{ 0ULL };

        struct TarjanFrame
        {
            size_t m_node;
            size_t m_edgeIdx;
        };
        std::vector<TarjanFrame> callStack{};

        for(size_t start{ 0ULL }; start < n; ++start)
        {
            if(disc[start] != kUnvisited) continue;

            disc[start] = low[start] = nextDisc++;
            onStack[start] = true;
            tarjanStack.push_back(start);
            callStack.push_back(TarjanFrame{ start, 0ULL });

            while(!callStack.empty())
            {
                TarjanFrame& top{ callStack.back() };
                const size_t u{ top.m_node };
                if(top.m_edgeIdx < adj[u].size())
                {
                    const size_t v{ adj[u][top.m_edgeIdx++] };
                    if(disc[v] == kUnvisited)
                    {
                        disc[v] = low[v] = nextDisc++;
                        onStack[v] = true;
                        tarjanStack.push_back(v);
                        callStack.push_back(TarjanFrame{ v, 0ULL });
                    }
                    else if(onStack[v])
                    {
                        low[u] = std::min(low[u], disc[v]);
                    }
                }
                else
                {
                    if(low[u] == disc[u])
                    {
                        const size_t sccId{ sccs.size() };
                        std::vector<size_t> comp{};
                        for(;;)
                        {
                            const size_t w{ tarjanStack.back() };
                            tarjanStack.pop_back();
                            onStack[w] = false;
                            nodeToScc[w] = sccId;

                            comp.push_back(w);
                            if(w == u) break;
                        }
                        sccs.push_back(std::move(comp));
                    }

                    callStack.pop_back();
                    if(!callStack.empty())
                    {
                        const size_t parent{ callStack.back().m_node };
                        low[parent] = std::min(low[parent], low[u]);
                    }
                }
            }
        }

        std::vector<uint32_t> bestDepth(n, 0U);
        std::vector<std::vector<size_t>> bestTrace(n);
        for(size_t id{ 0ULL }; id < n; ++id) bestTrace[id] = { id };

        for(size_t rev{ sccs.size() }; rev > 0ULL; --rev)
        {
            const size_t c{ rev - 1ULL };
            const std::vector<size_t>& comp{ sccs[c] };
            const bool cyclic{ comp.size() > 1ULL };

            for (const size_t u : comp)
            {
                if(cyclic) bestDepth[u] = kInfiniteCallDepth;

                const uint32_t nextDepth{
                    (bestDepth[u] == kInfiniteCallDepth) ? kInfiniteCallDepth : (bestDepth[u] + 1U)
                };
                for (const size_t v : adj[u])
                {
                    if(nodeToScc[v] == c) continue;

                    if(nextDepth > bestDepth[v])
                    {
                        bestDepth[v] = nextDepth;
                        bestTrace[v] = bestTrace[u];
                        bestTrace[v].push_back(v);
                    }
                }
            }
        }

        uint32_t repoMaxDepth{ 0U };
        for(size_t id{ 0ULL }; id < n; ++id)
        {
            FunctionMetrics& fn{ repo.m_files[nodes[id].m_fileIdx].m_functions[nodes[id].m_fnIdx] };
            fn.m_maxCallDepth = bestDepth[id];
            if(bestDepth[id] > repoMaxDepth) repoMaxDepth = bestDepth[id];

            fn.m_callDepthTrace.clear();
            for (const size_t stepId : bestTrace[id])
            {
                fn.m_callDepthTrace.push_back(fnPtrs[stepId]->m_name);
            }
        }
        repo.m_maxCallDepth = repoMaxDepth;

        // Violation passes: Short Functions, Directed Diamonds, Duplicate Calls, Pure Linear Chains
        repo.m_violations.clear();

        for(size_t u{ 0ULL }; u < n; ++u)
        {
            const FunctionMetrics& fn{ *fnPtrs[u] };
            if(fn.m_name == "<anonymous>" || fn.m_endLine < fn.m_startLine) continue;

            const uint32_t spanLines{ (fn.m_endLine - fn.m_startLine) + 1U };
            if(spanLines >= config.m_shortFuncMinLines && spanLines <= config.m_shortFuncMaxLines)
            {
                repo.m_violations.push_back(AnalysisViolation{ ViolationKind::ShortFunction, repo.m_files[nodes[u].m_fileIdx].m_filePath, fn.m_name, fn.m_startLine, "Short fn (" + std::to_string(spanLines) + "L): " + fn.m_name, "Violation: Cognitive load of jumping to a " + std::to_string(spanLines) + "-line function outweighs deduplication." });
            }
        }

        for(size_t a{ 0ULL }; a < n; ++a)
        {
            const FunctionMetrics& fnA{ *fnPtrs[a] };
            const std::string& fileA{ repo.m_files[nodes[a].m_fileIdx].m_filePath };

            for (const auto& [d, count] : callCounts[a])
            {
                if(count < 2ULL) continue;

                repo.m_violations.push_back(AnalysisViolation{ ViolationKind::DuplicateCall, fileA, fnA.m_name, fnA.m_startLine, "Duplicate call: " + fnA.m_name + " -> " + fnPtrs[d]->m_name + " (x" + std::to_string(count) + ")", "Violation: Duplicate work. " + fnA.m_name + " calls " + fnPtrs[d]->m_name + " " + std::to_string(count) + " times; likely can be done once and cached." });
            }

            if(adj[a].size() < 2ULL) continue;

            const std::unordered_set<size_t> directSet(adj[a].begin(), adj[a].end());
            std::unordered_map<size_t, std::vector<size_t>> sinkBranches{};

            for (const size_t b : adj[a])
            {
                const std::unordered_set<size_t> reachable{ collectReachableCallees(b, adj) };
                for (const size_t target : reachable)
                {
                    if(target == a) continue;

                    sinkBranches[target].push_back(b);

                    if(target != b && directSet.contains(target))
                    {
                        const std::string diagram{
                            formatViolationDiamondDiagram(fnA.m_name, fnPtrs[b]->m_name, {}, fnPtrs[target]->m_name)
                        };
                        repo.m_violations.push_back(AnalysisViolation{ ViolationKind::DirectedDiamond, fileA, fnA.m_name, fnA.m_startLine, "Diamond: " + fnA.m_name + " -> " + fnPtrs[b]->m_name + " -> " + fnPtrs[target]->m_name, diagram + "\n\nViolation: Blurring access. " + fnA.m_name + " calls " + fnPtrs[target]->m_name + " both directly and through " + fnPtrs[b]->m_name + "." });
                    }
                }
            }

            for (const auto& [d, branches] : sinkBranches)
            {
                if(branches.size() < 2ULL || directSet.contains(d)) continue;

                const std::string diagram{
                    formatViolationDiamondDiagram(
                        fnA.m_name,
                        fnPtrs[branches[0]]->m_name,
                        fnPtrs[branches[1]]->m_name,
                        fnPtrs[d]->m_name)
                };
                repo.m_violations.push_back(AnalysisViolation{ ViolationKind::DuplicateCall, fileA, fnA.m_name, fnA.m_startLine, "Duplicate call: " + fnA.m_name + " -> {" + fnPtrs[branches[0]]->m_name + ", " + fnPtrs[branches[1]]->m_name + "} -> " + fnPtrs[d]->m_name, diagram + "\n\nViolation: Duplicate work across sibling call paths." });
            }
        }

        std::unordered_set<size_t> visitedChainNodes{};
        for(size_t a{ 0ULL }; a < n; ++a)
        {
            for (const size_t b : adj[a])
            {
                if(inDegree[b] != 1ULL || adj[b].size() != 1ULL || visitedChainNodes.contains(b)) continue;

                std::vector<size_t> chain{ a, b };
                size_t cur{ b };
                while(adj[cur].size() == 1ULL)
                {
                    const size_t next{ adj[cur][0] };
                    if(next == a || visitedChainNodes.contains(next)) break;

                    visitedChainNodes.insert(cur);
                    chain.push_back(next);
                    if(inDegree[next] != 1ULL) break;

                    cur = next;
                }

                if(chain.size() >= 3ULL)
                {
                    std::string pathStr{};
                    for(size_t i{ 0ULL }; i < chain.size(); ++i)
                    {
                        if(i > 0ULL) pathStr += " -> ";

                        pathStr += fnPtrs[chain[i]]->m_name;
                    }
                    repo.m_violations.push_back(AnalysisViolation{ ViolationKind::PureLinearChain, repo.m_files[nodes[a].m_fileIdx].m_filePath, fnPtrs[a]->m_name, fnPtrs[a]->m_startLine, "Linear chain: " + pathStr, "Violation: Prefer flat sequential orchestration from " + fnPtrs[a]->m_name + "." });
                }
            }
        }
    }

    RepoAnalysisResult aggregateRepoAnalysis(std::vector<FileAnalysisResult> fileResults, const AnalysisConfig& config)
    {
        RepoAnalysisResult repo{};
        repo.m_files = std::move(fileResults);

        const size_t W{ config.m_cloneWindowTokens };
        const size_t minDistinct{ std::min(W, config.m_minDistinctWindowTokens) };
        const uint64_t highPow{ (W > 0ULL) ? powRollingCloneBase(W - 1ULL) : 1ULL };

        std::unordered_map<uint64_t, std::vector<CloneOccurrence>> hashToOccurrences{};
        std::vector<std::vector<uint8_t>> dupMasks(repo.m_files.size());
        std::unordered_map<uint64_t, size_t> windowTokenCounts{};

        for(size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
        {
            const FileAnalysisResult& f{ repo.m_files[fIdx] };
            repo.m_totalCodeLines += f.m_codeLines;
            repo.m_totalCommentLines += f.m_commentLines;
            repo.m_totalBlankLines += f.m_blankLines;

            repo.m_totalStyleLines += f.m_styleOnlyLines;
            repo.m_totalStatements += f.m_logicalStatements;
            repo.m_totalComplexity += f.m_totalComplexity;
            repo.m_totalAstTokens += f.m_totalAstTokens;

            dupMasks[fIdx].assign(f.m_normalizedTokens.size(), 0U);
            if(W == 0ULL || f.m_normalizedTokens.size() < W) continue;

            windowTokenCounts.clear();
            uint64_t rolling{ 0ULL };

            for(size_t i{ 0ULL }; i < f.m_normalizedTokens.size(); ++i)
            {
                const uint64_t entering{ f.m_normalizedTokens[i].m_hash };
                ++windowTokenCounts[entering];

                if(i < W)
                {
                    rolling = (rolling * kCloneRollingBase) + entering;
                    if((i + 1ULL) < W) continue;
                }
                else
                {
                    const uint64_t leaving{ f.m_normalizedTokens[i - W].m_hash };
                    if(const auto it{ windowTokenCounts.find(leaving) }; it != windowTokenCounts.end())
                    {
                        if(--it->second == 0ULL) windowTokenCounts.erase(it);
                    }

                    rolling = ((rolling - (leaving * highPow)) * kCloneRollingBase) + entering;
                }

                if(windowTokenCounts.size() < minDistinct) continue;

                const size_t startIdx{ (i + 1ULL) - W };
                hashToOccurrences[rolling].push_back(CloneOccurrence{ f.m_filePath, f.m_normalizedTokens[startIdx].m_line, f.m_normalizedTokens[i].m_line, startIdx, W });
            }
        }

        std::unordered_map<std::string_view, size_t> pathToIdx{};
        for(size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
        {
            pathToIdx.emplace(repo.m_files[fIdx].m_filePath, fIdx);
        }

        for (auto& [hash, occs] : hashToOccurrences)
        {
            if(!hasNonOverlappingClonePair(occs)) continue;

            for (const CloneOccurrence& occ : occs)
            {
                const size_t fIdx{ pathToIdx.at(occ.m_filePath) };
                for(size_t k{ 0ULL }; k < occ.m_tokenCount; ++k)
                {
                    dupMasks[fIdx][occ.m_tokenStart + k] = 1U;
                }
            }
            repo.m_cloneGroups.push_back(CloneGroup{ hash, std::move(occs) });
        }

        for(size_t fIdx{ 0ULL }; fIdx < dupMasks.size(); ++fIdx)
        {
            size_t fileDupTokens{ 0ULL };
            std::vector<uint32_t>& dupLines{ repo.m_files[fIdx].m_duplicatedLines };
            dupLines.clear();
            const std::vector<AstToken>& tokens{ repo.m_files[fIdx].m_normalizedTokens };

            for(size_t tIdx{ 0ULL }; tIdx < dupMasks[fIdx].size(); ++tIdx)
            {
                if(dupMasks[fIdx][tIdx] != 0U)
                {
                    ++fileDupTokens;
                    const uint32_t line{ tokens[tIdx].m_line };
                    if(dupLines.empty() || dupLines.back() != line) dupLines.push_back(line);
                }
            }
            std::sort(dupLines.begin(), dupLines.end());

            dupLines.erase(std::unique(dupLines.begin(), dupLines.end()), dupLines.end());
            repo.m_files[fIdx].m_duplicatedAstTokens = fileDupTokens;
            repo.m_duplicatedAstTokens += fileDupTokens;
        }

        computeRepoCallGraphAndViolations(repo, config);
        return repo;
    }
}