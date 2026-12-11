load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "view",
    srcs = [
        "compositor.cpp",
        "graph_menu_model.cpp",
        "graph_menu_view.cpp",
        "menu_model.cpp",
        "menu_view.cpp",
        "view_buffer.cpp",
        "window.cpp",
    ],
    hdrs = [
        "compositor.h",
        "graph_menu_model.h",
        "graph_menu_view.h",
        "menu_model.h",
        "menu_view.h",
        "view_buffer.h",
        "window.h",
    ],
    deps = [
        "//document",
        "//protocol",
        "@utf8proc",
    ],
    visibility = ["//visibility:public"],
)

cc_test(
    name = "test_view",
    srcs = [
        "tests/test_window.cpp",
        "tests/test_menu_model.cpp",
        "tests/test_graph_menu_model.cpp",
        "tests/test_graph_menu_view.cpp",
        "tests/test_compositor.cpp",
        "tests/test_view_buffer.cpp",
        "tests/test_menu_view.cpp",
    ],
    deps = [
        ":view",
        "//document",
        "//protocol",
        "@googletest//:gtest_main",
    ],
)
