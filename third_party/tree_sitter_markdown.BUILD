load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "tree_sitter_markdown",
    srcs = [
        "tree-sitter-markdown/src/parser.c",
        "tree-sitter-markdown/src/scanner.c",
    ],
    hdrs = [
        "tree-sitter-markdown/src/tree_sitter/parser.h",
    ],
    includes = [
        "tree-sitter-markdown/src",
    ],
    deps = ["@tree_sitter//:tree_sitter"],
    visibility = ["//visibility:public"],
)
