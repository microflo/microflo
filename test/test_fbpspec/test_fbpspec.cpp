/*
 * MicroFlo 2.0 — shared fbp-spec conformance suite runner.
 *
 * Runs the volvelle platform's component suites (../volvelle by default)
 * against the compiled-in MicroFlo components. Skips gracefully when the
 * suites are not available locally; CI checks the volvelle repo out next
 * to this one so the suites always run there.
 */

#include "microflo/microflo.h"
#include "microflo/io.hpp"
#include "Runner.hpp"

#include "components/components.hpp"

#include <sys/stat.h>
#include <dirent.h>

#include <string>
#include <vector>
#include <vector>

static bool dirExists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool fileExists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

// Discovers <dir>/<group>/<Component>.json suite files and .rec datasheets
static std::vector<std::string> discoverSuites(const std::string &root)
{
    std::vector<std::string> suites;
    DIR *dir = opendir(root.c_str());
    if (!dir) {
        return suites;
    }
    struct dirent *group = 0;
    while ((group = readdir(dir)) != 0) {
        const std::string name = group->d_name;
        if (name == "." || name == "..") {
            continue;
        }
        const std::string groupDir = root + "/" + name;
        if (!dirExists(groupDir.c_str())) {
            continue;
        }
        DIR *gd = opendir(groupDir.c_str());
        if (!gd) {
            continue;
        }
        struct dirent *entry = 0;
        while ((entry = readdir(gd)) != 0) {
            const std::string file = entry->d_name;
            if (file.length() > 5 && file.substr(file.length() - 5) == ".json") {
                suites.push_back(groupDir + "/" + file);
            } else if (file.length() > 4 && file.substr(file.length() - 4) == ".rec") {
                suites.push_back(groupDir + "/" + file);
            }
        }
        closedir(gd);
    }
    closedir(dir);
    return suites;
}

int main(int argc, char **argv)
{
    const char *suiteDir = argc > 1 ? argv[1] : "../volvelle/platform/web/noflo/spec";

    if (!dirExists(suiteDir)) {
        printf("fbp-spec: suite directory %s not available, skipping\n", suiteDir);
        return 0; // skip, not fail: the suites are an external checkout
    }

    ComponentRegistry registry;
    if (!registerPureComponents(registry)) {
        fprintf(stderr, "fbp-spec: component registration failed\n");
        return 2;
    }

    const std::vector<std::string> suites = discoverSuites(suiteDir);
    if (suites.empty()) {
        printf("fbp-spec: no suites found under %s, skipping\n", suiteDir);
        return 0;
    }

    FbpSpec::Runner runner(registry);
    std::string currentComponent;
    for (const std::string &suite : suites) {
        // Suite-level component name applies to all its cases (the JSON
        // suites carry one; a .rec datasheet names the component on its
        // Topic: line and the runner resolves it from the compiled model)
        // Keep the suite's component name in our own storage: assigning a
        // JsonVariant's const char* would dangle once `doc` goes out of
        // scope at the end of this iteration.
        if (suite.size() <= 4 || suite.substr(suite.size() - 4) != ".rec") {
            FILE *f = fopen(suite.c_str(), "rb");
            if (!f) {
                continue;
            }
            fseek(f, 0, SEEK_END);
            const long size = ftell(f);
            fseek(f, 0, SEEK_SET);
            std::vector<char> buf(size + 1);
            const size_t len = fread(buf.data(), 1, size, f);
            fclose(f);
            buf[len] = '\0';
            JsonDocument doc;
            if (!deserializeJson(doc, buf.data(), len)) {
                const char *component = doc["component"] | (const char *)0;
                currentComponent = component ? component : "";
            } else {
                currentComponent.clear();
            }
        } else {
            currentComponent.clear();
        }
        runner.currentComponent_ = currentComponent.empty() ? 0 : currentComponent.c_str();
        runner.runSuiteFile(suite.c_str());
    }

    printf("fbp-spec: %d passed, %d failed (%d suites)\n",
           runner.passed, runner.failures, (int)suites.size());
    return runner.failures > 0 ? 1 : 0;
}
