load("@rules_cc//cc:defs.bzl", "cc_binary")

cc_binary(
    name = "spectre",
    srcs = [
        "main.cpp",
    ],
    deps = [
        "//document",
        "//driver",
        "//editing",
        "//input",
        "//platform",
        "//protocol",
        "//state",
        "//terminal",
        "//view",
        "//workers",
        "//workspace",
    ],
    visibility = ["//visibility:public"],
)