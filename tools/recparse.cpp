/*
 * .rec datasheet compiler driver for MicroFlo 2.0 (native host tool).
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Runs the datasheet compiler (graphs/recparse2.fbp) on the native build
 * through tools/RecCompiler.hpp and prints the compiled suite model (JSON),
 * with error texts on stderr. Exit status 0 only when the graph reported
 * no errors and emitted its document-done bang.
 *
 * Debug env: MF_EDGE=1 logs every edge delivery, MF_TRACE=1 logs sends.
 *
 * Host-side authoring tool: links the CMake-built library whose PUBLIC
 * engine limits (768 nodes / 1024 edges / 8192 messages) exceed the
 * firmware contract's defaults. The compiler graph is a dataflow program
 * of ~680 nodes. The embedded defaults apply to device deployments, not
 * this native utility.
 */

#include "RecCompiler.hpp"

namespace {

std::string readFile(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(2);
    }
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        s.append(buf, n);
    }
    fclose(f);
    return s;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: recparse <compiler-graph.fbp.json> <source.rec>\n");
        return 2;
    }
    const std::string graphJson = readFile(argv[1]);
    const std::string source = readFile(argv[2]);

    fprintf(stderr, "[trace] compiling\n");
    RecCompiler compiler;
    const RecCompilerResult result = compiler.compile(graphJson.data(), graphJson.size(),
                                                      source.data(), source.size());

    for (const std::string &err : result.errors) {
        fprintf(stderr, "recparse error: %s\n", err.c_str());
    }
    printf("%s\n", result.suiteJson.c_str());
    return result.ok ? 0 : 1;
}
