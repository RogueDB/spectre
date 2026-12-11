load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "indexing",
    srcs = [
        "ast_context.cpp",
        "background_indexer.cpp",
        "external_index_registry.cpp",
        "symbol_extractor.cpp",
        "symbol_index.cpp",
    ],
    hdrs = [
        "ast_context.h",
        "background_indexer.h",
        "external_index_registry.h",
        "symbol_extractor.h",
        "symbol_index.h",
    ],
    deps = [
        "//ast",
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_indexing",
    srcs = [
        "tests/test_ast_context.cpp",
        "tests/test_symbol_extractor.cpp",
        "tests/test_symbol_index.cpp",
        "tests/test_background_indexer.cpp",
    ],
    deps = [
        ":indexing",
        "//ast",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)