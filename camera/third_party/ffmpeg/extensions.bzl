"""Bzlmod extension for system (apt) FFmpeg development libraries."""

def _find_include_dir(repository_ctx, prefix, component):
    arch = repository_ctx.os.arch
    multiarch = "aarch64-linux-gnu" if arch in ["aarch64", "arm64"] else "x86_64-linux-gnu"
    for base in [prefix + "/include", prefix + "/include/" + multiarch]:
        candidate = repository_ctx.path(base + "/" + component)
        if candidate.exists:
            return candidate
    fail("FFmpeg header directory not found for {} under {}".format(component, prefix))

def _find_lib_dir(repository_ctx, prefix, components):
    arch = repository_ctx.os.arch
    multiarch = "aarch64-linux-gnu" if arch in ["aarch64", "arm64"] else "x86_64-linux-gnu"
    for base in [prefix + "/lib/" + multiarch, prefix + "/lib64", prefix + "/lib"]:
        if all([repository_ctx.path(base + "/" + c + ".so").exists for c in components]):
            return repository_ctx.path(base)
    fail("FFmpeg libraries {} not found under {}".format(components, prefix))

def _ffmpeg_repository_impl(repository_ctx):
    prefix = repository_ctx.getenv("FFMPEG_PREFIX", repository_ctx.attr.prefix)
    components = ["libavcodec", "libavformat", "libavutil", "libswscale"]
    lib_dir = _find_lib_dir(repository_ctx, prefix, components)
    repository_ctx.symlink(lib_dir, "lib")
    for component in components:
        repository_ctx.symlink(_find_include_dir(repository_ctx, prefix, component), component)
    repository_ctx.symlink(Label("//third_party/ffmpeg:ffmpeg.BUILD"), "BUILD.bazel")

ffmpeg_repository = repository_rule(
    implementation = _ffmpeg_repository_impl,
    attrs = {
        "prefix": attr.string(default = "/usr"),
    },
    environ = ["FFMPEG_PREFIX"],
    local = True,
    configure = True,
)

def _ffmpeg_extension_impl(_ctx):
    ffmpeg_repository(name = "ffmpeg")

ffmpeg = module_extension(
    implementation = _ffmpeg_extension_impl,
)
