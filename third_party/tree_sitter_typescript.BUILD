load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "tree_sitter_typescript",
    srcs = [
        "typescript/src/parser.c",
        "typescript/src/scanner.c",
    ],
    hdrs = [
        "common/scanner.h",
        "typescript/src/tree_sitter/parser.h",
    ],
    includes = [
        "typescript/src",
    ],
    deps = ["@tree_sitter//:tree_sitter"],
    visibility = ["//visibility:public"],
)
