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
    ],
    hdrs = [
        "history.h",
        "search.h",
        "fuzzy_match.h",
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
    deps = [":search_rs"],
)

cc_test(
    name = "search_test",
    srcs = ["tests/test_search.cpp"],
    deps = [
        ":algorithms",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "test_history",
    srcs = ["tests/test_history.cpp"],
    deps = [
        ":algorithms",
        "@googletest//:gtest_main",
    ],
)
