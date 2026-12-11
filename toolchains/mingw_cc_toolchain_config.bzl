load("@bazel_tools//tools/build_defs/cc:action_names.bzl", "ACTION_NAMES")
load(
    "@bazel_tools//tools/cpp:cc_toolchain_config_lib.bzl",
    "artifact_name_pattern",
    "feature",
    "flag_group",
    "flag_set",
    "tool_path",
)
load("@rules_cc//cc/common:cc_common.bzl", "cc_common")

def _impl(ctx):
    c_actions = [
        ACTION_NAMES.c_compile,
    ]
    cpp_actions = [
        ACTION_NAMES.cpp_compile,
        ACTION_NAMES.cpp_header_parsing,
        ACTION_NAMES.cpp_module_compile,
    ]
    compile_actions = c_actions + cpp_actions
    link_actions = [
        ACTION_NAMES.cpp_link_executable,
        ACTION_NAMES.cpp_link_dynamic_library,
        ACTION_NAMES.cpp_link_nodeps_dynamic_library,
    ]

    tool_paths = [
        tool_path(name = "gcc", path = "/usr/bin/x86_64-w64-mingw32-gcc"),
        tool_path(name = "g++", path = "/usr/bin/x86_64-w64-mingw32-g++"),
        tool_path(name = "cpp", path = "/usr/bin/x86_64-w64-mingw32-cpp"),
        tool_path(name = "ld", path = "/usr/bin/x86_64-w64-mingw32-ld"),
        tool_path(name = "ar", path = "/usr/bin/x86_64-w64-mingw32-ar"),
        tool_path(name = "nm", path = "/usr/bin/x86_64-w64-mingw32-nm"),
        tool_path(name = "objdump", path = "/usr/bin/x86_64-w64-mingw32-objdump"),
        tool_path(name = "strip", path = "/usr/bin/x86_64-w64-mingw32-strip"),
    ]

    cxx_builtin_include_directories = [
        "/usr/x86_64-w64-mingw32/include/c++/16.2.0",
        "/usr/x86_64-w64-mingw32/include/c++/16.2.0/x86_64-w64-mingw32",
        "/usr/x86_64-w64-mingw32/include/c++/16.2.0/backward",
        "/usr/lib/gcc/x86_64-w64-mingw32/16.2.0/include",
        "/usr/lib/gcc/x86_64-w64-mingw32/16.2.0/include-fixed",
        "/usr/x86_64-w64-mingw32/include",
    ]

    artifact_name_patterns = [
        artifact_name_pattern(
            category_name = "executable",
            prefix = "",
            extension = ".exe",
        ),
    ]

    features = [
        feature(
            name = "default_compile_flags",
            enabled = True,
            flag_sets = [
                flag_set(
                    actions = compile_actions,
                    flag_groups = [
                        flag_group(
                            flags = [
                                "-Wno-builtin-macro-redefined",
                                "-D__DATE__=\"redacted\"",
                                "-D__TIMESTAMP__=\"redacted\"",
                                "-D__TIME__=\"redacted\"",
                            ],
                        ),
                    ],
                ),
                flag_set(
                    actions = c_actions,
                    flag_groups = [
                        flag_group(
                            flags = [
                                "-std=c11",
                                "-Wno-incompatible-pointer-types-discards-qualifiers",
                            ],
                        ),
                    ],
                ),
                flag_set(
                    actions = cpp_actions,
                    flag_groups = [
                        flag_group(
                            flags = [
                                "-std=c++23",
                            ],
                        ),
                    ],
                ),
            ],
        ),
        feature(
            name = "default_link_flags",
            enabled = True,
            flag_sets = [
                flag_set(
                    actions = link_actions,
                    flag_groups = [
                        flag_group(
                            flags = [
                                "-static-libgcc",
                                "-static-libstdc++",
                                "-Wl,-Bstatic",
                                "-lpthread",
                                "-Wl,-Bdynamic",
                            ],
                        ),
                    ],
                ),
            ],
        ),
    ]

    return cc_common.create_cc_toolchain_config_info(
        ctx = ctx,
        toolchain_identifier = "linux-to-mingw64-x86_64",
        host_system_name = "local",
        target_system_name = "x86_64-w64-mingw32",
        target_cpu = "x64_windows",
        target_libc = "mingw64",
        compiler = "mingw-gcc",
        abi_version = "mingw64",
        abi_libc_version = "mingw64",
        tool_paths = tool_paths,
        cxx_builtin_include_directories = cxx_builtin_include_directories,
        artifact_name_patterns = artifact_name_patterns,
        features = features,
    )

mingw_cc_toolchain_config = rule(
    implementation = _impl,
    attrs = {},
)
