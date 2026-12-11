load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "menus",
    srcs = [
        "graph_dag.cpp",
    ],
    hdrs = [
        "graph_dag.h",
    ],
    deps = [
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_menus",
    srcs = [
        "tests/test_graph_dag.cpp",
    ],
    deps = [
        ":menus",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
