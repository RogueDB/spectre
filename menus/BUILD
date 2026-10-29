load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "menus",
    srcs = [
        "graph_menu.cpp",
        "menu_common.cpp",
        "menu_sources.cpp",
    ],
    hdrs = [
        "graph_menu.h",
        "menu_common.h",
        "menu_sources.h",
    ],
    deps = [
        "//actor",
        "//algorithms",
        "//document",
        "//view",
        "//workspace",
    ],
)

cc_test(
    name = "test_menus",
    srcs = [
        "tests/test_graph_menu.cpp",
        "tests/test_menu_common.cpp",
        "tests/test_menu_sources.cpp"
    ],
    deps = [
        ":menus",
        "@googletest//:gtest_main",
    ]
)

