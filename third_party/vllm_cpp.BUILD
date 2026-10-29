load("@rules_foreign_cc//foreign_cc:defs.bzl", "cmake")
load("@rules_cc//cc:defs.bzl", "cc_library")

filegroup(
    name = "all_srcs",
    srcs = glob(["**"]),
)

cmake(
    name = "vllm_cpp_build",
    lib_source = ":all_srcs",
    out_static_libs = ["libvllm.a"],
    out_include_dir = "include",
    generate_args = [
        "-GNinja",
        "-DVLLM_CPP_WITH_DIARIZATION=OFF",
        "-DVLLM_CPP_SERVER=OFF",       # Disables vllm-server binary and install rule
        "-DVLLM_BUILD_TESTS=OFF",
        "-DVLLM_BUILD_EXAMPLES=OFF",
    ],
    targets = [
        "vllm",
        "vllm_shared",
    ],
)

cc_library(
    name = "vllm_cpp",
    hdrs = [":vllm_cpp_build"],
    includes = ["include"],
    linkopts = [
        "-ldl",
        "-lpthread",
        "-lblake3",
    ],
    deps = [":vllm_cpp_build"],
    visibility = ["//visibility:public"],
)
