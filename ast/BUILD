load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "ast",
    srcs = [
        "ast.cpp",
    ],
    hdrs = [
        "ast.h",
    ],
    deps = [
        "//protocol",
        "@tree_sitter",
        "@tree_sitter_c",
        "@tree_sitter_c_sharp",
        "@tree_sitter_cpp",
        "@tree_sitter_go",
        "@tree_sitter_java",
        "@tree_sitter_javascript",
        "@tree_sitter_markdown",
        "@tree_sitter_proto",
        "@tree_sitter_python",
        "@tree_sitter_rust",
        "@tree_sitter_typescript",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_ast",
    srcs = [
        "tests/test_ast.cpp",
    ],
    deps = [
        "//ast",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)