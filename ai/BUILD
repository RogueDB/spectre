load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
	name = "ai",
	srcs = [
		"ai_config.cpp",
		"agent_manager.cpp",
		"graph_rag.cpp",
		"llm_client.cpp",
	],
	hdrs = [
		"ai_config.h",
		"agent_manager.h",
		"graph_rag.h",
		"llm_client.h",
	],
	deps = [
		"@llama_cpp//:llama_cpp",
		"//algorithms",
		"//actor",
		"//workspace",
	],
)

cc_test(
	name = "test_ai",
	srcs = [
		"tests/test_ai_config.cpp",
		"tests/test_graph_rag.cpp",
		"tests/test_llm_client.cpp",
	],
	deps = [
		":ai",
		"//document",
        "@googletest//:gtest_main",
    ]
)
