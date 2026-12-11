load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "input",
    srcs = [
        "input.cpp",
    ],
    hdrs = [
        "input.h",
    ],
    deps = [
        "//protocol",
        "@utf8proc",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_input",
    srcs = [
        "tests/test_input.cpp",
    ],
    deps = [
        ":input",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
