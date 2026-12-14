# PlatformIO pre-script: embed the compiled graphs (the .fbp parser graph
# AND the recparse2 datasheet compiler) for the test_fbpspec suite. The
# CMake build (test/CMakeLists.txt) generates both units with the same
# *_graph_cpp.py tools; this replicates that for `pio test`.
Import("env")

import os
import subprocess


if "test" in env.GetBuildType():
    project_dir = env.subst("$PROJECT_DIR")
    for graph_json, generator, symbol in (
        ("fbpparse.fbp.json", "fbpparse_graph_cpp.py", "FBPPARSE_GRAPH_JSON"),
        ("recparse2.fbp.json", "recparse_graph_cpp.py", "RECPARSE_GRAPH_JSON"),
    ):
        out = os.path.join(env.subst("$BUILD_DIR"), graph_json.replace(".json", "_graph.cpp"))
        print(f"Embedding graphs/{graph_json} for the test runners")
        subprocess.check_call(
            [
                env.subst("$PYTHONEXE"),
                os.path.join(project_dir, "tools", generator),
                os.path.join(project_dir, "graphs", graph_json),
                out,
            ]
        )
        # The generated unit is a plain string literal: it needs none of the
        # project build_flags, so compiling it now (before BuildProgram
        # applies env flags) is safe.
        env.Append(PIOBUILDFILES=[env.Object(env.File(out))])
