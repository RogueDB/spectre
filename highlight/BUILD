load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "highlight",
    srcs = [
        "highlighter.cpp",
    ],
    hdrs = [
        "highlight_queries.h",
        "highlighter.h",
    ],
    deps = [
        "//ast",
        "//document",
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_highlight",
    srcs = [
        "tests/test_highlighter.cpp",
    ],
    deps = [
        ":highlight",
        "//ast",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
