load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "tree_sitter_javascript",
    srcs = [
        "src/parser.c",
        "src/scanner.c",
    ],
    hdrs = glob(["src/tree_sitter/*.h"]),
    includes = ["src"],
    deps = ["@tree_sitter//:tree_sitter"],
    visibility = ["//visibility:public"],
)

