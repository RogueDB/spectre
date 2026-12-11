load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "state",
    srcs = [
        "editor_state.cpp",
    ],
    hdrs = [
        "editor_state.h",
    ],
    deps = [
    	"//completion",
        "//document",
        "//input",
        "//platform",
        "//protocol",
        "//terminal",
        "//view",
        "//workspace",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_state",
    srcs = [
        "tests/test_editor_state.cpp",
    ],
    deps = [
        ":state",
        "//platform",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
