load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "history",
    srcs = [
        "history.cpp",
        "jj_client.cpp",
    ],
    hdrs = [
        "history.h",
        "jj_client.h",
    ],
    deps = [
        "//menus",
        "//protocol",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_history",
    srcs = [
        "tests/test_history.cpp",
        "tests/test_jj_client.cpp",
    ],
    deps = [
        ":history",
        "//menus",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
