load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "formatting",
    srcs = [
        "formatter.cpp",
    ],
    hdrs = [
        "formatter.h",
    ],
    deps = [
        "//ast",
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_formatting",
    srcs = [
        "tests/test_formatter.cpp",
    ],
    deps = [
        ":formatting",
        "//ast",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
