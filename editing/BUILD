load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "editing",
    srcs = [
        "motion.cpp",
        "operations.cpp",
    ],
    hdrs = [
        "motion.h",
        "operations.h",
    ],
    deps = [
        "//document",
        "//protocol",
        "//state",
        "//view",
        "//workspace",
        "@utf8proc",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_editing",
    srcs = [
        "tests/test_motion.cpp",
        "tests/test_operations.cpp",
    ],
    deps = [
        ":editing",
        "//document",
        "//protocol",
        "//state",
        "//view",
        "//workspace",
        "@googletest//:gtest_main",
    ],
)
