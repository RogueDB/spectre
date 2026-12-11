load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "terminal",
    srcs = [
        "terminal_process.cpp",
        "terminal_screen.cpp",
    ],
    hdrs = [
        "terminal_process.h",
        "terminal_screen.h",
    ],
    deps = [
        "//document",
        "//protocol",
        "@utf8proc",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_terminal",
    srcs = [
        "tests/test_terminal_screen.cpp",
        "tests/test_terminal_process.cpp",
    ],
    deps = [
        ":terminal",
        "//document",
        "@googletest//:gtest_main",
    ],
)
