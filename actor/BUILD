load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "actor",
    srcs = [
        "input.cpp",
        "movement.cpp",
        "user.cpp",
    ],
    hdrs = [
        "agent.h",
        "input.h",
        "movement.h",
        "user.h",
    ],
    deps = [
        "//document",
        "@utf8proc//:utf8proc",
    ],
)

cc_test(
    name = "test_actor",
    srcs = [
        "tests/test_input.cpp",
        "tests/test_movement.cpp",
        "tests/test_user.cpp"
    ],
    deps = [
        ":actor",
        "@googletest//:gtest_main",
    ]
)

