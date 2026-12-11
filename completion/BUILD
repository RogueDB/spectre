load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "completion",
    srcs = [
        "completion_engine.cpp",
        "completion_popup.cpp",
    ],
    hdrs = [
        "completion_engine.h",
        "completion_popup.h",
    ],
    deps = [
        "//ast",
        "//document",
        "//indexing",
        "//protocol",
        "//search",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_completion",
    srcs = [
        "tests/test_completion_engine.cpp",
        "tests/test_completion_popup.cpp",
    ],
    deps = [
        ":completion",
        "//ast",
        "//document",
        "//indexing",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)