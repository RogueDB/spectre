load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "commands",
    srcs = [
        "command_utilities.cpp",
        "editor_commands.cpp",
        "menu_dispatch.cpp",
        "replace_workflow.cpp",
        "ai_workflow.cpp",
    ],
    hdrs = [
        "command_utilities.h",
        "editor_commands.h",
        "menu_dispatch.h",
        "replace_workflow.h",
        "ai_workflow.h",
    ],
    deps = [
        "//actor",
        "//algorithms",
        "//compositor",
        "//document",
        "//menus",
        "//view",
        "//workspace",
        "@utf8proc//:utf8proc",
    ],
)

cc_test(
    name = "test_commands",
    srcs = [
        "tests/test_command_utilities.cpp",
        "tests/test_editor_commands.cpp",
        "tests/test_menu_dispatch.cpp",
        "tests/test_replace_workflow.cpp",
    ],
    deps = [
        ":commands",
        "@googletest//:gtest_main",
    ]
)

