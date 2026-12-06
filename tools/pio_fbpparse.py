# PlatformIO pre-script: embed the compiled .fbp parser graph for the
# test_fbpparse suite.
#
# The CMake build (test/CMakeLists.txt) generates fbpparse_graph.cpp with
# the same tools/fbpparse_graph_cpp.py and compiles it into the test
# binary. The PlatformIO test runner has no custom-command equivalent, so
# this script replicates it: for test builds (`pio test` runs
# `pio run -t __test`) the generated translation unit defining
# FBPPARSE_GRAPH_JSON is produced into the build directory and appended
# to PIOBUILDFILES, which BuildProgram links into every test runner.
#
# Registered as `extra_scripts = pre:tools/pio_fbpparse.py` in
# platformio.ini. Regular (non-test) builds — including the embedded
# compile-check environments, which inherit [env] — are a no-op.
Import("env")

import os
import subprocess


if "test" in env.GetBuildType():
    project_dir = env.subst("$PROJECT_DIR")
    out = os.path.join(env.subst("$BUILD_DIR"), "fbpparse_graph.cpp")
    print("Embedding graphs/fbpparse.fbp.json for test_fbpparse")
    subprocess.check_call(
        [
            env.subst("$PYTHONEXE"),
            os.path.join(project_dir, "tools", "fbpparse_graph_cpp.py"),
            os.path.join(project_dir, "graphs", "fbpparse.fbp.json"),
            out,
        ]
    )
    # The generated unit is a plain string literal: it needs none of the
    # project build_flags, so compiling it now (before BuildProgram
    # applies env flags) is safe.
    env.Append(PIOBUILDFILES=[env.Object(env.File(out))])
