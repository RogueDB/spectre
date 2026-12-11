load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "intelligence",
    srcs = [
        "ast_context.cpp",
        "background_indexer.cpp",
        "completion_engine.cpp",
        "completion_popup.cpp",
        "symbol_extractor.cpp",
        "symbol_index.cpp",
        "symbol_lookup.cpp",
    ],
    hdrs = [
        "ast_context.h",
        "background_indexer.h",
        "completion_engine.h",
        "completion_popup.h",
        "symbol_extractor.h",
        "symbol_index.h",
        "symbol_lookup.h",
    ],
    deps = [
        "//algorithms:algorithms",
        "//document:document",
        "@utf8proc//:utf8proc",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_intelligence",
    srcs = [
        "tests/test_ast_context.cpp",
        "tests/test_background_indexer.cpp",
        "tests/test_completion_engine.cpp",
        "tests/test_completion_popup.cpp",
        "tests/test_symbol_extractor.cpp",
        "tests/test_symbol_index.cpp",
        "tests/test_symbol_lookup.cpp",
    ],
    deps = [
        ":intelligence",
        "@googletest//:gtest_main",
    ],
)
