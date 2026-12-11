load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "analysis",
    srcs = [
        "metrics.cpp",
    ],
    hdrs = [
        "metrics.h",
    ],
    deps = [
        "//ast",
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_analysis",
    srcs = [
        "tests/test_metrics.cpp",
    ],
    deps = [
        "//analysis",
        "//ast",
        "@googletest//:gtest_main",
    ],
)