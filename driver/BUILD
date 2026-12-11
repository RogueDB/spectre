load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "driver",
    srcs = [
        "boot_modes.cpp",
        "graph_modes.cpp",
        "menu_modes.cpp",
        "terminal_modes.cpp",
    ],
    hdrs = [
        "boot_modes.h",
        "graph_modes.h",
        "menu_modes.h",
        "terminal_modes.h",
    ],
    deps = [
    	"//completion",
    	"//config",
        "//document",
        "//editing",
        "//input",
        "//platform",
        "//protocol",
        "//state",
        "//terminal",
        "//view",
        "//workspace",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_driver",
    srcs = [
    	"tests/test_boot_modes.cpp",
    	"tests/test_menu_modes.cpp",
    	"tests/test_graph_modes.cpp",
    	"tests/test_terminal_modes.cpp",
    ],
    deps = [
        ":driver",
        "@googletest//:gtest_main",
    ],
)
