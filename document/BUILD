load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "document",
    srcs = [
        "buffer.cpp",
        "formatter.cpp",
        "gap_buffer.cpp",
        "terminal_screen.cpp",
        "tree_sitter_wrapper.cpp",
    ],
    hdrs = [
        "appearance.h",
        "buffer.h",
        "formatter.h",
        "gap_buffer.h",
        "terminal_screen.h",
        "tree_sitter_wrapper.h",
    ],
    deps = [
        "@tree_sitter//:tree_sitter",
        "@tree_sitter_c//:tree_sitter_c",
        "@tree_sitter_c_sharp//:tree_sitter_c_sharp",
        "@tree_sitter_cpp//:tree_sitter_cpp",
        "@tree_sitter_go//:tree_sitter_go",
        "@tree_sitter_java//:tree_sitter_java",
        "@tree_sitter_javascript//:tree_sitter_javascript",
        "@tree_sitter_python//:tree_sitter_python",
        "@tree_sitter_rust//:tree_sitter_rust",
        "@tree_sitter_proto//:tree_sitter_proto",
        "@tree_sitter_typescript//:tree_sitter_typescript",
        "@tree_sitter_markdown//:tree_sitter_markdown",
        "@utf8proc//:utf8proc",
    ],
)

cc_test(
    name = "test_document",
    srcs = [
        "tests/test_buffer.cpp",
        "tests/test_formatter.cpp",
        "tests/test_gap_buffer.cpp",
        "tests/test_tree_sitter_wrapper.cpp",
    ],
    deps = [
        ":document",
        "@googletest//:gtest_main",
    ]
)

