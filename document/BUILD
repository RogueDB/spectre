load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "document",
    srcs = [
        "buffer.cpp",
        "gap_buffer.cpp",
        "tree_sitter_wrapper.cpp",
    ],
    hdrs = [
        "appearance.h",
        "buffer.h",
        "gap_buffer.h",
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
    ],
)

cc_test(
    name = "test_document",
    srcs = [
        "tests/test_buffer.cpp",
        "tests/test_gap_buffer.cpp",
        "tests/test_tree_sitter_wrapper.cpp",
    ],
    deps = [
        ":document",
        "@googletest//:gtest_main",
    ]
)

