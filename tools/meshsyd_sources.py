# PlatformIO extra script: builds MeshSyd's own sources (ui/, variants/) inside each env's build dir.
#
# src_dir is meshcore/src, so sources outside it used to be listed as +<../../ui/...> in build_src_filter.
# PlatformIO then puts their objects at $BUILD_DIR/../../ui = .pio/build/ui, a folder SHARED by every env:
# a C6 env reused CYD objects (link error "file in wrong format"), _usb/_debug envs reused objects built
# without their -D flags, and since MeshCore 1.19 (ui_task lives in the variant's target.cpp) a MeshSyd
# env linked the stock UI's target.o and crashed at boot.
#
# Instead, list them per env, relative to the project dir, one per line:
#   custom_meshsyd_src =
#     variants/ws_c6_lcd147        (a directory: everything in it)
#     ui/pocket/*.cpp              (a pattern or a single file)
# Post script (default), compiled with projenv: the same flags and include paths (meshcore/src, libraries)
# as the project's own sources.
Import("env", "projenv")
import os

lines = env.GetProjectOption("custom_meshsyd_src", "").split()
libs = []
for i, entry in enumerate(lines):
    path = os.path.join(env.subst("$PROJECT_DIR"), entry)
    if os.path.isdir(path):
        src_dir, pattern = path, "*"
    else:
        src_dir, pattern = os.path.dirname(path), os.path.basename(path)
    lib = projenv.BuildLibrary("$BUILD_DIR/meshsyd/src%d" % i,
                               src_dir, "+<%s>" % pattern)
    libs.append(lib)
# Linked like libraries (inside the toolchain's --start-group/--end-group, so order doesn't matter);
# main.cpp references ui_task / board / display, which pulls in the rest.
env.Append(LIBS=libs)
