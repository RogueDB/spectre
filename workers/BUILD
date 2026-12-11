load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "workers",
    srcs = [
        "worker_pool.cpp",
    ],
    hdrs = [
        "worker_pool.h",
    ],
    deps = [
        "//ai",
        "//analysis",
        "//ast",
        "//completion",
        "//formatting",
        "//highlight",
        "//history",
        "//indexing",
        "//platform",
        "//protocol",
        "//search",
        "//state",
        "//workspace",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_workers",
    srcs = [
        "tests/test_worker_pool.cpp",
    ],
    deps = [
        ":workers",
        "//analysis",
        "//platform",
        "//protocol",
        "//state",
        "@googletest//:gtest_main",
    ],
)
