load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "utf8proc",
    srcs = ["utf8proc.c"],
    hdrs = ["utf8proc.h"],
    textual_hdrs = ["utf8proc_data.c"],
    includes = ["."],
    defines = [
        "UTF8PROC_STATIC",
    ],
    visibility = ["//visibility:public"],
)
