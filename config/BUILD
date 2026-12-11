load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
	name = "config",
	srcs = [
		"external_deps.cpp"
	],
	hdrs = [
		"external_deps.h"
	],
	deps = [
		"//protocol",
	],
    visibility = ["//visibility:public"],
)