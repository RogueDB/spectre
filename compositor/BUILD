load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "compositor",
    srcs = [
        "compositor.cpp",
        "session.cpp",
    ],
    hdrs = [
        "compositor.h",
        "session.h",
    ],
    deps = [
        "//actor",
        "//algorithms",
        "//document",
        "//menus",
        "//view",
        "//workspace",
        "@utf8proc//:utf8proc",
    ],
)

cc_test(
    name = "test_compositor",
    srcs = [
        "tests/test_compositor.cpp",
        "tests/test_session.cpp",
    ],
    deps = [
        ":compositor",
        "@googletest//:gtest_main",
    ]
)
    
