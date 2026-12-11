load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "platform",
    srcs = [
        "terminal.cpp",
        "clipboard.cpp",
    ],
    hdrs = [
        "terminal.h",
        "clipboard.h",
    ],
    linkopts = select({
        "@platforms//os:windows": ["-luser32"],
        "//conditions:default": [],
    }),
    visibility = ["//visibility:public"],
)


cc_test(
    name = "test_terminal",
    srcs = [
        "tests/test_terminal.cpp",
    ],
    deps = [
        ":platform",
        "@googletest//:gtest_main",
    ],
)

