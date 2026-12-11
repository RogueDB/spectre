load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "document",
    srcs = [
        "buffer.cpp",
        "gap_buffer.cpp",
    ],
    hdrs = [
        "appearance.h",
        "buffer.h",
        "gap_buffer.h",
    ],
    deps = [
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_document",
    srcs = [
        "tests/test_buffer.cpp",
        "tests/test_gap_buffer.cpp",
    ],
    deps = [
        ":document",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
