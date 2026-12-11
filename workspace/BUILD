load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "workspace",
    srcs = [
        "session.cpp",
        "workspace.cpp",
    ],
    hdrs = [
        "session.h",
        "workspace.h",
    ],
    deps = [
    	"//config",
        "//document",
        "//protocol",
        "//view",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_workspace",
    srcs = [
        "tests/test_workspace.cpp",
        "tests/test_session.cpp",
    ],
    deps = [
        ":workspace",
        "//document",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
