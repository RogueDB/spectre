load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")
load("@rules_rust//rust:defs.bzl", "rust_static_library")

rust_static_library(
    name = "search_rs",
    srcs = [
        "search.rs",
    ],
    rustc_flags = select({
        "@platforms//os:windows": [
            "--emit=dep-info,link=$(BINDIR)/v2/search/search_rs.lib",
        ],
        "//conditions:default": [],
    }),
    deps = [
        "@rogue_crates//:grep",
        "@rogue_crates//:ignore",
    ],
    visibility = ["//visibility:private"],
)

cc_library(
    name = "search",
    srcs = [
        "fuzzy_match.cpp",
        "search.cpp",
    ],
    hdrs = [
        "fuzzy_match.h",
        "search.h",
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
        "//protocol",
        "//view",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_search",
    srcs = [
        "tests/test_search.cpp",
    ],
    deps = [
        ":search",
        "//protocol",
        "//view",
        "@googletest//:gtest_main",
    ],
)