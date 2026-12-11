load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")
load("@rules_rust//rust:defs.bzl", "rust_static_library")

package(default_visibility = ["//visibility:public"])

rust_static_library(
    name = "search_rs",
    srcs = ["search.rs"],
    rustc_flags = select({
        "@platforms//os:windows": [
            "--emit=dep-info,link=$(BINDIR)/algorithms/search_rs.lib",
        ],
        "//conditions:default": [],
    }),
    visibility = ["//visibility:private"],
    deps = [
        "@rogue_crates//:grep",
        "@rogue_crates//:ignore",
    ],
)

cc_library(
    name = "algorithms",
    srcs = [
        "history.cpp",
        "search.cpp",
        "fuzzy_match.cpp",
        "metrics.cpp",
    ],
    hdrs = [
        "history.h",
        "search.h",
        "fuzzy_match.h",
        "metrics.h",
    ],
    linkopts = select({
        "@platforms//os:windows": [
            "-lws2_32",
            "-luserenv",
            "-lbcrypt",
            "-lntdll",
        ],
        "//conditions:default": [
            "-lpthread",
            "-ldl",
        ],
    }),
    deps = [
        ":search_rs",
        "@tree_sitter//:tree_sitter",
    ],
)

cc_test(
    name = "test_algorithms",
    srcs = [
        "tests/test_search.cpp",
        "tests/test_history.cpp",
        "tests/test_metrics.cpp",
    ],
    deps = [
        ":algorithms",
        "@googletest//:gtest_main",
        "@tree_sitter//:tree_sitter",
        "@tree_sitter_cpp//:tree_sitter_cpp",
        "@tree_sitter_python//:tree_sitter_python",
    ],
)