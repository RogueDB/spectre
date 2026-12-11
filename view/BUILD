load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "view",
    srcs = [
        "graph_menu_view.cpp",
        "graph_menu_model.cpp",
        "menu_model.cpp",
        "menu_view.cpp",
        "view_buffer.cpp",
        "window.cpp",
    ],
    hdrs = [
        "graph_menu_model.h",
        "graph_menu_view.h",
        "menu_model.h",
        "menu_view.h",
        "render_region.h",
        "view_buffer.h",
        "window.h",
    ],
    deps = [
        "//document",
        "@utf8proc//:utf8proc",
    ],
)

cc_test(
    name = "test_view",
    srcs = [
        "tests/test_graph_menu_view.cpp",
        "tests/test_menu_view.cpp",
        "tests/test_view_buffer.cpp",
        "tests/test_window.cpp",
    ],
    deps = [
        ":view",
        "@googletest//:gtest_main",
    ]
)
    
