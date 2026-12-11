#ifndef TREE_SITTER_WRAPPER_H
#define TREE_SITTER_WRAPPER_H

#include <tree_sitter/api.h>
#include <cstddef>
#include <memory>
#include <string_view>
#include "buffer.h"

extern "C"
{
    const TSLanguage* tree_sitter_c();
    const TSLanguage* tree_sitter_cpp();
    const TSLanguage* tree_sitter_go();
    const TSLanguage* tree_sitter_javascript();
    const TSLanguage* tree_sitter_rust();
    const TSLanguage* tree_sitter_java();
    const TSLanguage* tree_sitter_c_sharp();
    const TSLanguage* tree_sitter_python();
    const TSLanguage* tree_sitter_proto();
    const TSLanguage* tree_sitter_typescript();
    const TSLanguage* tree_sitter_markdown();
}

namespace rogue
{
    // C
    constexpr std::string_view kCHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings & Escapes
        (string_literal) @string
        (char_literal) @string
        (system_lib_string) @string
        (escape_sequence) @string.escape

        ;; Numbers, Booleans & Constants
        (number_literal) @number
        (null) @constant.builtin
        (true) @boolean
        (false) @boolean

        ;; Preprocessor Directives
        (preproc_include "#include" @preproc)
        (preproc_def "#define" @preproc)
        (preproc_function_def "#define" @preproc)
        (preproc_ifdef ["#ifdef" "#ifndef" "#endif"] @preproc)
        (preproc_if ["#if" "#endif"] @preproc)
        (preproc_elif "#elif" @preproc)
        (preproc_else "#else" @preproc)
        (preproc_directive) @preproc
        (preproc_def name: (identifier) @constant)
        (preproc_function_def name: (identifier) @function.macro)

        ;; Types
        (primitive_type) @type.builtin
        (sized_type_specifier) @type.builtin
        (type_identifier) @type

        ;; Storage, Declaration & Qualifier Keywords
        (storage_class_specifier) @keyword.storage
        (type_qualifier) @keyword.storage
        [
          "struct" "union" "enum" "typedef" "inline" "sizeof"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "if" "else" "for" "while" "do" "switch" "case" "default"
          "break" "continue" "return" "goto"
        ] @keyword

        ;; Parameters & Struct/Union Members
        (parameter_declaration declarator: (identifier) @variable.parameter)
        (parameter_declaration declarator: (pointer_declarator declarator: (identifier) @variable.parameter))
        (field_declaration declarator: (field_identifier) @variable.member)
        (field_expression field: (field_identifier) @variable.member)

        ;; Functions & Function-Pointer Member Calls
        (function_declarator declarator: (identifier) @function)
        (call_expression function: (identifier) @function)
        (call_expression function: (field_expression field: (field_identifier) @function.method))
        )"
    };

    // C++
    constexpr std::string_view kCppHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings & Escapes
        (string_literal) @string
        (raw_string_literal) @string
        (char_literal) @string
        (system_lib_string) @string
        (escape_sequence) @string.escape

        ;; Numbers, Booleans & Built-in Values
        (number_literal) @number
        (null) @constant.builtin
        (true) @boolean
        (false) @boolean
        (this) @variable.builtin

        ;; Preprocessor Directives & Attributes
        (preproc_include "#include" @preproc)
        (preproc_def "#define" @preproc)
        (preproc_function_def "#define" @preproc)
        (preproc_ifdef ["#ifdef" "#ifndef" "#endif"] @preproc)
        (preproc_if ["#if" "#endif"] @preproc)
        (preproc_elif "#elif" @preproc)
        (preproc_else "#else" @preproc)
        (preproc_directive) @preproc
        (preproc_def name: (identifier) @constant)
        (preproc_function_def name: (identifier) @function.macro)
        (attribute) @attribute

        ;; Types & Namespaces
        (primitive_type) @type.builtin
        (sized_type_specifier) @type.builtin
        (auto) @type.builtin
        (type_identifier) @type
        (namespace_identifier) @namespace

        ;; Storage, Declaration & Modifier Keywords
        [
          "class" "struct" "union" "enum" "namespace"
          "template" "typename" "typedef" "using"
          "public" "protected" "private"
          "const" "constexpr" "static" "inline" "virtual"
          "override" "final" "explicit" "extern" "mutable"
          "volatile" "friend" "operator" "decltype" "noexcept"
          "sizeof" "alignof" "new" "delete"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "if" "else" "for" "while" "do" "switch" "case" "default"
          "break" "continue" "return" "goto" "try" "catch" "throw"
        ] @keyword

        ;; Parameters & Member Variables
        (parameter_declaration declarator: (identifier) @variable.parameter)
        (parameter_declaration declarator: (reference_declarator (identifier) @variable.parameter))
        (parameter_declaration declarator: (pointer_declarator declarator: (identifier) @variable.parameter))
        (field_declaration declarator: (field_identifier) @variable.member)
        (field_expression field: (field_identifier) @variable.member)

        ;; Functions & Member Function Calls (after field_expression so calls win)
        (function_declarator declarator: (identifier) @function)
        (function_declarator declarator: (field_identifier) @function.method)
        (function_declarator declarator: (qualified_identifier name: (identifier) @function))
        (function_declarator declarator: (destructor_name (identifier) @function))
        (call_expression function: (identifier) @function)
        (call_expression function: (qualified_identifier name: (identifier) @function))
        (call_expression function: (template_function name: (identifier) @function))
        (call_expression function: (field_expression field: (field_identifier) @function.method))
        )"
    };

    // Go
    constexpr std::string_view kGoHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings & Escapes
        (interpreted_string_literal) @string
        (raw_string_literal) @string
        (rune_literal) @string
        (escape_sequence) @string.escape

        ;; Numbers & Constants
        (int_literal) @number
        (float_literal) @number
        (imaginary_literal) @number
        (true) @boolean
        (false) @boolean
        (nil) @constant.builtin
        (iota) @constant.builtin

        ;; Types & Packages
        (package_identifier) @namespace
        (type_identifier) @type

        ;; Storage & Declaration Keywords
        [
          "package" "import" "func" "var" "const" "type"
          "struct" "interface" "map" "chan"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "return" "go" "defer" "if" "else" "for" "range"
          "switch" "case" "default" "select" "break" "continue"
          "fallthrough" "goto"
        ] @keyword

        ;; Parameters & Member Fields
        (parameter_declaration name: (identifier) @variable.parameter)
        (field_declaration name: (field_identifier) @variable.member)
        (selector_expression field: (field_identifier) @variable.member)

        ;; Functions & Method Calls
        (function_declaration name: (identifier) @function)
        (method_declaration name: (field_identifier) @function.method)
        (call_expression function: (identifier) @function)
        (call_expression function: (selector_expression field: (field_identifier) @function.method))
        )"
    };

    // JavaScript
    constexpr std::string_view kJsHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings, Regex & Escapes
        (string) @string
        (template_string) @string
        (regex) @string
        (escape_sequence) @string.escape

        ;; Numbers, Booleans & Built-ins
        (number) @number
        (true) @boolean
        (false) @boolean
        (null) @constant.builtin
        (undefined) @constant.builtin
        (this) @variable.builtin
        (super) @variable.builtin

        ;; Types / Classes
        (class_declaration name: (identifier) @type)
        (new_expression constructor: (identifier) @type)

        ;; Storage & Declaration Keywords
        [
          "function" "var" "let" "const" "class" "extends"
          "static" "get" "set" "import" "export" "from" "as"
          "async" "new" "delete" "typeof" "instanceof" "void" "in" "of"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "return" "if" "else" "for" "while" "do" "switch" "case"
          "default" "break" "continue" "yield" "await"
          "try" "catch" "finally" "throw" "debugger"
        ] @keyword

        ;; Parameters & Properties / Members
        (formal_parameters (identifier) @variable.parameter)
        (pair key: (property_identifier) @variable.member)
        (shorthand_property_identifier) @variable.member
        (member_expression property: (property_identifier) @variable.member)

        ;; Functions & Method Calls
        (function_declaration name: (identifier) @function)
        (method_definition name: (property_identifier) @function.method)
        (variable_declarator name: (identifier) @function value: (arrow_function))
        (variable_declarator name: (identifier) @function value: (function_expression))
        (call_expression function: (identifier) @function)
        (call_expression function: (member_expression property: (property_identifier) @function.method))
        )"
    };

    // Rust
    constexpr std::string_view kRustHighlightQuery{
        R"(
        ;; Comments
        (line_comment) @comment
        (block_comment) @comment

        ;; Strings & Escapes
        (string_literal) @string
        (raw_string_literal) @string
        (char_literal) @string
        (escape_sequence) @string.escape

        ;; Numbers, Booleans & Built-ins
        (integer_literal) @number
        (float_literal) @number
        (boolean_literal) @boolean
        (self) @variable.builtin

        ;; Attributes, Lifetimes & Macros
        (attribute_item) @attribute
        (inner_attribute_item) @attribute
        (lifetime) @attribute
        (macro_definition name: (identifier) @function.macro)
        (macro_invocation macro: (identifier) @function.macro)
        (macro_invocation macro: (scoped_identifier name: (identifier) @function.macro))

        ;; Types & Modules
        (primitive_type) @type.builtin
        (type_identifier) @type
        (scoped_identifier path: (identifier) @namespace)

        ;; Storage & Declaration Keywords
        (mutable_specifier) @keyword.storage
        (crate) @keyword.storage
        [
          "fn" "let" "const" "static" "struct" "enum" "trait"
          "impl" "type" "mod" "use" "pub" "extern" "unsafe"
          "async" "ref" "move" "dyn" "where" "as"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "if" "else" "match" "for" "in" "while" "loop"
          "break" "continue" "return" "await"
        ] @keyword

        ;; Parameters & Member Fields
        (parameter pattern: (identifier) @variable.parameter)
        (field_declaration name: (field_identifier) @variable.member)
        (field_expression field: (field_identifier) @variable.member)

        ;; Functions & Method Calls
        (function_item name: (identifier) @function)
        (call_expression function: (identifier) @function)
        (call_expression function: (scoped_identifier name: (identifier) @function))
        (call_expression function: (field_expression field: (field_identifier) @function.method))
        )"
    };

    // Java
    constexpr std::string_view kJavaHighlightQuery{
        R"(
        ;; Comments
        (line_comment) @comment
        (block_comment) @comment

        ;; Strings
        (string_literal) @string
        (character_literal) @string

        ;; Numbers, Booleans & Built-ins
        (decimal_integer_literal) @number
        (hex_integer_literal) @number
        (octal_integer_literal) @number
        (binary_integer_literal) @number
        (decimal_floating_point_literal) @number
        (hex_floating_point_literal) @number
        (true) @boolean
        (false) @boolean
        (null_literal) @constant.builtin
        (this) @variable.builtin
        (super) @variable.builtin

        ;; Annotations
        (marker_annotation) @attribute
        (annotation name: (identifier) @attribute)

        ;; Types & Packages
        (integral_type) @type.builtin
        (floating_point_type) @type.builtin
        (boolean_type) @type.builtin
        (void_type) @type.builtin
        (type_identifier) @type
        (class_declaration name: (identifier) @type)
        (interface_declaration name: (identifier) @type)
        (enum_declaration name: (identifier) @type)
        (record_declaration name: (identifier) @type)
        (package_declaration (scoped_identifier) @namespace)
        (package_declaration (identifier) @namespace)

        ;; Storage & Declaration Keywords
        [
          "package" "import" "class" "interface" "enum"
          "extends" "implements" "public" "private" "protected"
          "static" "final" "abstract" "synchronized" "volatile"
          "transient" "native" "new" "instanceof" "throws"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "if" "else" "for" "while" "do" "switch" "case" "default"
          "break" "continue" "return" "try" "catch" "finally" "throw" "assert"
        ] @keyword

        ;; Parameters & Member Fields
        (formal_parameter name: (identifier) @variable.parameter)
        (field_declaration declarator: (variable_declarator name: (identifier) @variable.member))
        (field_access field: (identifier) @variable.member)

        ;; Methods & Constructors
        (constructor_declaration name: (identifier) @type)
        (method_declaration name: (identifier) @function.method)
        (method_invocation name: (identifier) @function.method)
        )"
    };

    // C#
    constexpr std::string_view kCSharpHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings
        (string_literal) @string
        (verbatim_string_literal) @string
        (character_literal) @string

        ;; Numbers, Booleans & Built-ins
        (integer_literal) @number
        (real_literal) @number
        (boolean_literal) @boolean
        (null_literal) @constant.builtin
        "this" @variable.builtin
        "base" @variable.builtin

        ;; Attributes & Preprocessor Directives
        (attribute name: (identifier) @attribute)
        (preproc_define) @preproc
        (preproc_undef) @preproc
        (preproc_region) @preproc
        (preproc_endregion) @preproc
        (preproc_pragma) @preproc
        (preproc_nullable) @preproc
        (preproc_error) @preproc
        (preproc_warning) @preproc
        (preproc_line) @preproc

        ;; Types & Namespaces
        (predefined_type) @type.builtin
        (class_declaration name: (identifier) @type)
        (struct_declaration name: (identifier) @type)
        (interface_declaration name: (identifier) @type)
        (enum_declaration name: (identifier) @type)
        (constructor_declaration name: (identifier) @type)
        (namespace_declaration name: (identifier) @namespace)
        (namespace_declaration name: (qualified_name) @namespace)

        ;; Storage & Declaration Keywords
        (implicit_type) @keyword.storage
        [
          "namespace" "using" "class" "struct" "interface" "enum"
          "delegate" "event" "public" "private" "protected" "internal"
          "static" "readonly" "const" "virtual" "override" "abstract"
          "sealed" "partial" "async" "extern" "unsafe" "ref" "out" "in"
          "params" "new" "typeof" "sizeof" "is" "as" "get" "set"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "if" "else" "for" "foreach" "while" "do" "switch" "case"
          "default" "break" "continue" "return" "goto"
          "try" "catch" "finally" "throw" "yield" "await"
          "lock" "checked" "unchecked"
        ] @keyword

        ;; Parameters, Fields & Properties
        (parameter name: (identifier) @variable.parameter)
        (field_declaration (variable_declaration (variable_declarator (identifier) @variable.member)))
        (property_declaration name: (identifier) @variable.member)
        (member_access_expression name: (identifier) @variable.member)

        ;; Methods & Invocations
        (method_declaration name: (identifier) @function.method)
        (invocation_expression function: (identifier) @function)
        (invocation_expression function: (member_access_expression name: (identifier) @function.method))
        )"
    };

    // Python
    constexpr std::string_view kPythonHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings & Escapes
        (string) @string
        (escape_sequence) @string.escape

        ;; Numbers, Booleans & Constants
        (integer) @number
        (float) @number
        (true) @boolean
        (false) @boolean
        (none) @constant.builtin

        ;; Decorators
        (decorator) @attribute

        ;; Types & Classes
        (class_definition name: (identifier) @type)
        (type (identifier) @type)

        ;; Storage, Declaration & Logical Keywords
        [
          "def" "class" "lambda" "import" "from" "as"
          "global" "nonlocal" "async" "del"
          "is" "in" "not" "and" "or"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "if" "elif" "else" "for" "while" "break" "continue"
          "return" "yield" "await" "try" "except" "finally"
          "raise" "with" "pass" "assert"
        ] @keyword

        ;; Parameters & Attributes
        (parameters (identifier) @variable.parameter)
        (typed_parameter (identifier) @variable.parameter)
        (default_parameter name: (identifier) @variable.parameter)
        (attribute attribute: (identifier) @variable.member)

        ;; Functions & Method Calls
        (function_definition name: (identifier) @function)
        (call function: (identifier) @function)
        (call function: (attribute attribute: (identifier) @function.method))
        )"
    };

    // Protocol Buffers (proto2 / proto3 / editions)
    constexpr std::string_view kProtoHighlightQuery{
        R"(
        ;; Comments & Strings
        (comment) @comment
        (string) @string
        [
          "\"proto2\"" "\"proto3\""
        ] @string

        ;; Numbers & Booleans
        (int_lit) @number
        (float_lit) @number
        (bool) @boolean

        ;; File Directives & Options
        [
          "syntax" "edition" "package" "import" "option"
          "public" "weak" "reserved" "extensions" "extend"
        ] @preproc

        ;; Declarations & Field Modifiers
        [
          "message" "enum" "service" "rpc" "oneof" "map"
          "repeated" "optional" "required" "stream"
        ] @keyword.storage

        ;; RPC / Range Keywords
        [
          "returns" "to" "max"
        ] @keyword

        ;; Package Namespace
        (package (full_ident) @namespace)

        ;; Built-in Scalar Types first, then User Types (messages/enums/services override scalar)
        (type) @type.builtin
        (key_type) @type.builtin
        (message_name) @type
        (enum_name) @type
        (service_name) @type
        (message_or_enum_type) @type

        ;; RPC Methods
        (rpc_name) @function

        ;; Fields & Enum Values
        (field (identifier) @variable.member)
        (oneof_field (identifier) @variable.member)
        (map_field (identifier) @variable.member)
        (enum_field (identifier) @constant)
        )"
    };
    
    // TypeScript
    constexpr std::string_view kTsHighlightQuery{
        R"(
        ;; Comments
        (comment) @comment

        ;; Strings, Regex & Escapes
        (string) @string
        (template_string) @string
        (regex) @string
        (escape_sequence) @string.escape

        ;; Numbers, Booleans & Built-ins
        (number) @number
        (true) @boolean
        (false) @boolean
        (null) @constant.builtin
        (undefined) @constant.builtin
        (this) @variable.builtin
        (super) @variable.builtin

        ;; Decorators
        (decorator) @attribute

        ;; Types, Interfaces & Namespaces
        (predefined_type) @type.builtin
        (type_identifier) @type
        (class_declaration name: (type_identifier) @type)
        (interface_declaration name: (type_identifier) @type)
        (type_alias_declaration name: (type_identifier) @type)
        (enum_declaration name: (identifier) @type)
        (new_expression constructor: (identifier) @type)

        ;; Storage, Declaration & Type-System Keywords
        [
          "function" "var" "let" "const" "class" "extends" "implements"
          "interface" "type" "enum" "namespace" "module" "declare"
          "abstract" "public" "private" "protected" "readonly" "override"
          "static" "get" "set" "import" "export" "from" "as" "satisfies"
          "async" "new" "delete" "typeof" "keyof" "instanceof" "void"
          "in" "of" "is" "infer" "asserts"
        ] @keyword.storage

        ;; Control Flow Keywords
        [
          "return" "if" "else" "for" "while" "do" "switch" "case"
          "default" "break" "continue" "yield" "await"
          "try" "catch" "finally" "throw" "debugger"
        ] @keyword

        ;; Parameters, Properties & Members
        (required_parameter pattern: (identifier) @variable.parameter)
        (optional_parameter pattern: (identifier) @variable.parameter)
        (property_signature name: (property_identifier) @variable.member)
        (public_field_definition name: (property_identifier) @variable.member)
        (pair key: (property_identifier) @variable.member)
        (shorthand_property_identifier) @variable.member
        (member_expression property: (property_identifier) @variable.member)

        ;; Functions & Method Calls
        (function_declaration name: (identifier) @function)
        (function_signature name: (identifier) @function)
        (method_definition name: (property_identifier) @function.method)
        (method_signature name: (property_identifier) @function.method)
        (variable_declarator name: (identifier) @function value: (arrow_function))
        (variable_declarator name: (identifier) @function value: (function_expression))
        (call_expression function: (identifier) @function)
        (call_expression function: (member_expression property: (property_identifier) @function.method))
        )"
    };

    // Markdown (block grammar: tree_sitter_markdown)
    constexpr std::string_view kMarkdownHighlightQuery{
        R"(
        ;; Headings
        (atx_heading (atx_h1_marker) @keyword)
        (atx_heading (atx_h2_marker) @keyword)
        (atx_heading (atx_h3_marker) @keyword)
        (atx_heading (atx_h4_marker) @keyword)
        (atx_heading (atx_h5_marker) @keyword)
        (atx_heading (atx_h6_marker) @keyword)
        (atx_heading heading_content: (inline) @type)
        (setext_heading heading_content: (paragraph) @type)
        (setext_h1_underline) @keyword
        (setext_h2_underline) @keyword

        ;; Code Blocks
        (fenced_code_block_delimiter) @preproc
        (info_string (language) @namespace)
        (code_fence_content) @string
        (indented_code_block) @string

        ;; Blockquotes & Thematic Breaks
        (block_quote_marker) @comment
        (block_quote (paragraph) @comment)
        (thematic_break) @comment

        ;; Lists & Task Lists
        (list_marker_minus) @keyword.storage
        (list_marker_plus) @keyword.storage
        (list_marker_star) @keyword.storage
        (list_marker_dot) @keyword.storage
        (list_marker_parenthesis) @keyword.storage
        (task_list_marker_checked) @boolean
        (task_list_marker_unchecked) @constant.builtin

        ;; Link Reference Definitions
        (link_reference_definition (link_label) @function)
        (link_reference_definition (link_destination) @string)
        (link_reference_definition (link_title) @comment)

        ;; Tables & Raw HTML
        (pipe_table_header) @type
        (pipe_table_delimiter_row) @comment
        (html_block) @preproc
        )"
    };

    struct TSPtrDeleter
    {
        void operator()(TSParser* p) const noexcept { if (p) ts_parser_delete(p); }
        void operator()(TSTree* t) const noexcept { if (t) ts_tree_delete(t); }
        void operator()(TSQuery* q) const noexcept { if (q) ts_query_delete(q); }
        void operator()(TSQueryCursor* c) const noexcept { if (c) ts_query_cursor_delete(c); }
    };
    
    struct AstInnerRange
    {
        size_t m_begin{ 0ULL };
        size_t m_end{ 0ULL };
        bool m_linewise{ false };
        bool m_found{ false };
    };

    using TSParserPtr = std::unique_ptr<TSParser, TSPtrDeleter>;
    using TSTreePtr = std::unique_ptr<TSTree, TSPtrDeleter>;
    using TSQueryPtr = std::unique_ptr<TSQuery, TSPtrDeleter>;
    using TSQueryCursorPtr = std::unique_ptr<TSQueryCursor, TSPtrDeleter>;

    class TreeSitterAdapter
    {
    public:
        TreeSitterAdapter();
        ~TreeSitterAdapter() = default;

        bool initializeLanguage(const TSLanguage* language, std::string_view highlightQuerySource);
        void resetTree() noexcept { m_tree.reset(); }
        void parse(Buffer& buffer);

        // AST Semantic Navigation (UTF-8 byte offsets)
        [[nodiscard]] size_t findMatchingNodeBoundary(size_t byteOffset) const;
        [[nodiscard]] size_t findNextSiblingBoundary(size_t byteOffset) const;
        [[nodiscard]] size_t findPrevSiblingBoundary(size_t byteOffset) const;
        [[nodiscard]] size_t findParentNodeStart(size_t byteOffset) const;
        [[nodiscard]] AstInnerRange findInnerRange(Buffer& buffer, size_t byteOffset);

        // Syntax Highlighting Application
        void applyHighlighting(Buffer& buffer);

    private:
        TSParserPtr m_parser{ nullptr };
        TSTreePtr m_tree{ nullptr };
        TSQueryPtr m_highlightQuery{ nullptr };
        TSQueryCursorPtr m_queryCursor{ nullptr };

        [[nodiscard]] TSNode getNodeAtByte(size_t byteOffset) const;
    };
}

#endif // TREE_SITTER_WRAPPER_H
