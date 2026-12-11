load("@rules_foreign_cc//foreign_cc:defs.bzl", "cmake")
load("@rules_cc//cc:defs.bzl", "cc_import", "cc_library")

filegroup(
    name = "all_srcs",
    srcs = glob(["**"]),
)

# ---------------------------------------------------------------------------
# 1. Linux CUDA Build (rules_foreign_cc) — tagged "manual" so Bazel does not
#    analyze it when targeting @platforms//os:windows on a Linux host.
# ---------------------------------------------------------------------------
cmake(
    name = "llama_cpp_build_linux",
    lib_source = ":all_srcs",
    out_static_libs = [
        "libllama.a",
        "libggml.a",
        "libggml-base.a",
        "libggml-cpu.a",
        "libggml-cuda.a",
    ],
    out_include_dir = "include",
    alwayslink = True,
    tags = ["manual"],
    copts = [
        "-w",
    ],
    cache_entries = {
        "CMAKE_CXX_FLAGS_RELEASE": "-O3 -DNDEBUG -std=c++17",
    },
    env = {
        "CUDA_PATH": "/opt/cuda",
        "CUDACXX": "/opt/cuda/bin/nvcc",
        "PATH": "/opt/cuda/bin:/usr/local/sbin:/usr/local/bin:/usr/bin",
    },
    generate_args = [
        "-GNinja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_SHARED_LIBS=OFF",
        "-DGGML_STATIC=ON",
        "-DGGML_NATIVE=OFF",
        "-DGGML_OPENMP=OFF",
        "-DGGML_CUDA=ON",
        "-DCMAKE_CUDA_COMPILER=/opt/cuda/bin/nvcc",
        "-DCUDAToolkit_ROOT=/opt/cuda",
        "-DCMAKE_CUDA_ARCHITECTURES=75",
        "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=mold",
        "-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=mold",
        "-DCMAKE_MODULE_LINKER_FLAGS=-fuse-ld=mold",
        "-DLLAMA_BUILD_COMMON=OFF",
        "-DLLAMA_BUILD_APP=OFF",
        "-DLLAMA_BUILD_TESTS=OFF",
        "-DLLAMA_BUILD_EXAMPLES=OFF",
        "-DLLAMA_BUILD_TOOLS=OFF",
        "-DLLAMA_BUILD_SERVER=OFF",
        "-DLLAMA_CURL=OFF",
    ],
    targets = [
        "llama",
    ],
)

# ---------------------------------------------------------------------------
# 2. Windows MinGW Cross-Build — runs CMake + Ninja directly, bypassing
#    rules_foreign_cc's unsupported target_os == "windows" check.
# ---------------------------------------------------------------------------
genrule(
    name = "llama_cpp_mingw_gen",
    srcs = [":all_srcs"],
    outs = [
        "mingw_out/libllama.a",
        "mingw_out/libggml.a",
        "mingw_out/libggml-base.a",
        "mingw_out/libggml-cpu.a",
    ],
    cmd = """
        set -euo pipefail
        SRC_DIR="$$(dirname $$(echo $(locations :all_srcs) | tr ' ' '\\n' | grep -E '(^|/)CMakeLists\\.txt$$' | head -n 1))"
        BUILD_DIR="$$(mktemp -d)"
        INSTALL_DIR="$$(mktemp -d)"
        trap 'rm -rf "$$BUILD_DIR" "$$INSTALL_DIR"' EXIT

        /usr/bin/cmake -S "$$SRC_DIR" -B "$$BUILD_DIR" -GNinja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX="$$INSTALL_DIR" \
            -DCMAKE_SYSTEM_NAME=Windows \
            -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
            -DCMAKE_C_COMPILER=/usr/bin/x86_64-w64-mingw32-gcc \
            -DCMAKE_CXX_COMPILER=/usr/bin/x86_64-w64-mingw32-g++ \
            -DCMAKE_RC_COMPILER=/usr/bin/x86_64-w64-mingw32-windres \
            -DCMAKE_AR=/usr/bin/x86_64-w64-mingw32-ar \
            -DCMAKE_RANLIB=/usr/bin/x86_64-w64-mingw32-ranlib \
            -DCMAKE_FIND_ROOT_PATH=/usr/x86_64-w64-mingw32 \
            -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
            -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
            -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
            -DCMAKE_C_FLAGS_RELEASE="-O3 -DNDEBUG -mavx2 -mfma -mf16c -mbmi2 -mstackrealign -w" \
            -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG -std=c++17 -mavx2 -mfma -mf16c -mbmi2 -mstackrealign -fpermissive -w" \
            -DBUILD_SHARED_LIBS=OFF \
            -DGGML_STATIC=ON \
            -DGGML_NATIVE=OFF \
            -DGGML_OPENMP=OFF \
            -DGGML_CUDA=OFF \
            -DGGML_AVX=ON \
            -DGGML_AVX2=ON \
            -DGGML_FMA=ON \
            -DGGML_F16C=ON \
            -DGGML_BMI2=ON \
            -DLLAMA_BUILD_COMMON=OFF \
            -DLLAMA_BUILD_APP=OFF \
            -DLLAMA_BUILD_TESTS=OFF \
            -DLLAMA_BUILD_EXAMPLES=OFF \
            -DLLAMA_BUILD_TOOLS=OFF \
            -DLLAMA_BUILD_SERVER=OFF \
            -DLLAMA_CURL=OFF
            
       	/usr/bin/ninja -C "$$BUILD_DIR" llama

        copy_archive() {
            local base="$$1"
            local dest="$$2"
            local found
            found="$$(find "$$BUILD_DIR" \\( -name "lib$${base}.a" -o -name "$${base}.a" \\) | head -n 1)"
            if [ -z "$$found" ]; then
                echo "ERROR: Could not find lib$${base}.a or $${base}.a in $$BUILD_DIR" >&2
                find "$$BUILD_DIR" -name "*.a" >&2
                exit 1
            fi
            cp "$$found" "$$dest"
        }

        copy_archive "llama"     "$(location mingw_out/libllama.a)"
        copy_archive "ggml"      "$(location mingw_out/libggml.a)"
        copy_archive "ggml-base" "$(location mingw_out/libggml-base.a)"
        copy_archive "ggml-cpu"  "$(location mingw_out/libggml-cpu.a)"
    """,
    tags = ["manual"],
)

cc_import(
    name = "llama_mingw_lib",
    static_library = "mingw_out/libllama.a",
    alwayslink = True,
    tags = ["manual"],
)

cc_import(
    name = "ggml_mingw_lib",
    static_library = "mingw_out/libggml.a",
    alwayslink = True,
    tags = ["manual"],
)

cc_import(
    name = "ggml_base_mingw_lib",
    static_library = "mingw_out/libggml-base.a",
    alwayslink = True,
    tags = ["manual"],
)

cc_import(
    name = "ggml_cpu_mingw_lib",
    static_library = "mingw_out/libggml-cpu.a",
    alwayslink = True,
    tags = ["manual"],
)

# ---------------------------------------------------------------------------
# 3. Unified Public Target
# ---------------------------------------------------------------------------
cc_library(
    name = "llama_cpp",
    hdrs = select({
        "@platforms//os:windows": glob([
            "include/*.h",
            "ggml/include/*.h",
        ]),
        "//conditions:default": [":llama_cpp_build_linux"],
    }),
    includes = select({
        "@platforms//os:windows": [
            "include",
            "ggml/include",
        ],
        "//conditions:default": ["include"],
    }),
    linkopts = select({
        "@platforms//os:windows": [],
        "//conditions:default": [
            "-ldl",
            "-lpthread",
            "-lrt",
            "-L/opt/cuda/lib64",
            "-L/opt/cuda/lib64/stubs",
            "-Wl,--start-group",
            "-lcudart_static",
            "-lcublas_static",
            "-lcublasLt_static",
            "-lculibos",
            "-Wl,--end-group",
            "-lcuda",
        ],
    }),
    deps = select({
        "@platforms//os:windows": [
            ":llama_mingw_lib",
            ":ggml_mingw_lib",
            ":ggml_base_mingw_lib",
            ":ggml_cpu_mingw_lib",
        ],
        "//conditions:default": [
            ":llama_cpp_build_linux",
        ],
    }),
    visibility = ["//visibility:public"],
)