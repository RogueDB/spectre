load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "tree_sitter",
    srcs = ["lib/src/lib.c"],
    hdrs = glob(["lib/include/**/*.h"]),
    textual_hdrs = glob(
        [
            "lib/src/**/*.c",
            "lib/src/**/*.h",
        ],
        exclude = [
            "lib/src/lib.c",
            "lib/src/wasm-stdlib/**",
        ],
    ),
    includes = [
        "lib/include",
        "lib/src",
    ],
    copts = [
        "-std=c11",
        "-O3",
        "-fPIC",
    ],
    # Expose POSIX and BSD extensions in glibc for endianness & fdopen
    local_defines = [
        "_POSIX_C_SOURCE=200809L",
        "_DEFAULT_SOURCE",
        "_BSD_SOURCE",
    ],
    visibility = ["//visibility:public"],
)

