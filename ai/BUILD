load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "ai",
    srcs = [
        "agent_manager.cpp",
        "ai_config.cpp",
        "graph_rag.cpp",
        "llm_client.cpp",
    ],
    hdrs = [
        "agent_manager.h",
        "ai_config.h",
        "graph_rag.h",
        "llm_client.h",
    ],
    deps = [
        "//analysis",
        "//ast",
        "//history",
        "//indexing",
        "//protocol",
        "@llama_cpp",
    ],
    visibility = ["//visibility:public"],
)