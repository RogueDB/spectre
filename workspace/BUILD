load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "workspace",
    srcs = [
        "jj_client.cpp",
        "workspace.cpp",
    ],
    hdrs = [
        "control_lease.h",
        "jj_client.h",
        "workspace.h",
    ],
    deps = [
        "//actor",
        "//algorithms",
        "//document",
        "//intelligence",
        "//platform",
        "//view",
    ],
)

cc_test(
    name = "test_workspace",
    srcs = [
        "tests/test_jj_client.cpp",
        "tests/test_workspace.cpp",
    ],
    deps = [
        ":workspace",
        "@googletest//:gtest_main",
    ]
)

